#include "common.hpp"
#include "aimcore.hpp"
#include "SetupBonesReconst.hpp"
#include "nospread.hpp"
#include "velocity.hpp"
#include "WeaponData.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <strings.h>

namespace aimcore
{
static constexpr float k_axis_epsilon  = 1e-6f;
static constexpr float k_lateral_floor = 1e-4f;
static constexpr float k_far_limit     = 1e9f;
static constexpr float k_speed_unit    = 400.0f;

static constexpr unsigned k_bullet_mask        = MASK_SOLID | CONTENTS_HITBOX;
static constexpr int k_hitgroup_head           = 1;
static constexpr int k_dmg_buckshot            = 1 << 29;
static constexpr float k_miss_extension        = 40.0f;
static constexpr float k_single_quiet_time     = 1.25f;
static constexpr float k_multi_quiet_time      = 0.25f;
static constexpr float k_default_spread_half   = 0.5f;
static constexpr int k_fixed_pattern_max       = 14;
static constexpr float k_fixed_pattern_jitter  = 0.07f;
static constexpr float k_full_charge_damage    = 150.0f;
static constexpr int k_max_weapon_modes        = 2;
static constexpr int k_vtable_scan_limit       = 2048;
static constexpr int k_fire_bullet_spread_disp = 65;

static constexpr float k_axis_dirs[6][3] = { { 1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f } };

static constexpr const char *k_semantic_bones[HITBOXES_SIZE] = { "bip_head", "bip_pelvis", "bip_spine_0", "bip_spine_1", "bip_spine_2", "bip_spine_3", "bip_upperArm_L", "bip_lowerArm_L", "bip_hand_L", "bip_upperArm_R", "bip_lowerArm_R", "bip_hand_R", "bip_hip_L", "bip_knee_L", "bip_foot_L", "bip_hip_R", "bip_knee_R", "bip_foot_R" };

static bool finiteVec(const Vector &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct Layout
{
    const studiohdr_t *hdr{ nullptr };
    int set{ -1 };
    int count{ 0 };
    int index[HITBOXES_SIZE]{};
    uint64_t head_mask{ 0 };
    uint64_t solid_mask{ 0 };
};

static constexpr std::size_t k_layout_cache = 64;
static std::vector<Layout> layouts;

static void clearLayouts()
{
    layouts.clear();
}

static const Layout *layoutFor(CachedEntity *ent)
{
    if (!ent || CE_BAD(ent) || !g_IModelInfo)
        return nullptr;
    const model_t *model = EntGetModel(RAW_ENT(ent));
    if (!model)
        return nullptr;
    const studiohdr_t *hdr = g_IModelInfo->GetStudiomodel(model);
    if (!hdr)
        return nullptr;
    const int set_id = CE_INT(ent, netvar.iHitboxSet);
    if (set_id < 0 || set_id >= hdr->numhitboxsets)
        return nullptr;

    for (auto const &cached : layouts)
        if (cached.hdr == hdr && cached.set == set_id)
            return &cached;

    const mstudiohitboxset_t *set = hdr->pHitboxSet(set_id);
    if (!set)
        return nullptr;

    Layout layout;
    layout.hdr   = hdr;
    layout.set   = set_id;
    layout.count = std::min(set->numhitboxes, CACHE_MAX_HITBOXES);
    for (int &slot : layout.index)
        slot = -1;

    int named = 0;
    for (int i = 0; i < layout.count; ++i)
    {
        const mstudiobbox_t *box = set->pHitbox(i);
        if (!box || box->bone < 0 || box->bone >= hdr->numbones)
            continue;
        const mstudiobone_t *bone = hdr->pBone(box->bone);
        if (!bone)
            continue;
        if (box->group == k_hitgroup_head)
            layout.head_mask |= 1ULL << i;
        if (bone->contents & k_bullet_mask)
            layout.solid_mask |= 1ULL << i;
        const char *name = bone->pszName();
        if (!name)
            continue;
        for (int s = 0; s < HITBOXES_SIZE; ++s)
        {
            if (layout.index[s] < 0 && std::strcmp(name, k_semantic_bones[s]) == 0)
            {
                layout.index[s] = i;
                ++named;
                break;
            }
        }
    }
    if (!named)
        for (int s = 0; s < HITBOXES_SIZE; ++s)
            layout.index[s] = s < layout.count ? s : -1;

    if (layouts.capacity() < k_layout_cache)
        layouts.reserve(k_layout_cache);
    if (layouts.size() >= k_layout_cache)
        layouts.clear();
    layouts.push_back(layout);
    return &layouts.back();
}

int hitboxIndex(CachedEntity *ent, int semantic)
{
    if (semantic < 0 || semantic >= HITBOXES_SIZE)
        return -1;
    const Layout *layout = layoutFor(ent);
    if (!layout)
        return -1;
    return layout->index[semantic];
}

bool isHeadHitbox(CachedEntity *ent, int index)
{
    if (index < 0 || index >= CACHE_MAX_HITBOXES)
        return false;
    if (const Layout *layout = layoutFor(ent))
        return index < layout->count && ((layout->head_mask >> index) & 1ULL);
    auto *cached = ent && CE_GOOD(ent) ? ent->hitboxes.GetHitbox(index) : nullptr;
    return cached && cached->bbox && cached->bbox->group == k_hitgroup_head;
}

bool hitboxShootable(CachedEntity *ent, int index)
{
    if (index < 0 || index >= CACHE_MAX_HITBOXES)
        return false;
    if (const Layout *layout = layoutFor(ent))
        return index < layout->count && ((layout->solid_mask >> index) & 1ULL);
    return true;
}

static bool boxFromMatrix(const mstudiobbox_t *bbox, const matrix3x4_t &m, Box &out)
{
    out = Box{};
    if (!bbox)
        return false;
    out.origin.Init(m[0][3], m[1][3], m[2][3]);
    if (!finiteVec(out.origin))
        return false;

    for (int i = 0; i < 3; ++i)
    {
        Vector column(m[0][i], m[1][i], m[2][i]);
        const float len = column.Length();
        if (!(len > k_axis_epsilon) || !std::isfinite(len))
            return false;
        out.axis[i] = column / len;
        const float a = bbox->bbmin[i] * len;
        const float b = bbox->bbmax[i] * len;
        if (!std::isfinite(a) || !std::isfinite(b))
            return false;
        out.lo[i] = std::min(a, b);
        out.hi[i] = std::max(a, b);
    }

    out.bbox  = bbox;
    out.valid = true;
    return true;
}

bool resolveBox(CachedEntity *ent, int hitbox, Box &out)
{
    out = Box{};
    if (!ent || CE_BAD(ent) || hitbox < 0)
        return false;
    auto *cached = ent->hitboxes.GetHitbox(hitbox);
    if (!cached || !cached->bbox)
        return false;
    const int bone = cached->bbox->bone;
    if (bone < 0 || bone >= (int) ent->hitboxes.bones.size())
        return false;
    return boxFromMatrix(cached->bbox, ent->hitboxes.bones[bone], out);
}

Probe probeBox(const Box &box, const Vector &origin, const Vector &dir)
{
    Probe result;
    if (!box.valid || !finiteVec(origin) || !finiteVec(dir))
        return result;

    const Vector rel = origin - box.origin;
    float local[3];
    float step[3];
    float near_t = 0.0f;
    float far_t  = FLT_MAX;

    for (int i = 0; i < 3; ++i)
    {
        local[i] = rel.Dot(box.axis[i]);
        step[i]  = dir.Dot(box.axis[i]);
        if (std::fabs(step[i]) < k_axis_epsilon)
        {
            if (local[i] < box.lo[i] || local[i] > box.hi[i])
                return result;
            continue;
        }
        float t0 = (box.lo[i] - local[i]) / step[i];
        float t1 = (box.hi[i] - local[i]) / step[i];
        if (t0 > t1)
            std::swap(t0, t1);
        near_t = std::max(near_t, t0);
        far_t  = std::min(far_t, t1);
        if (near_t > far_t)
            return result;
    }

    if (!std::isfinite(near_t) || !std::isfinite(far_t) || far_t <= 0.0f || far_t > k_far_limit)
        return result;

    result.enter = near_t;
    result.exit  = far_t;
    result.hit   = true;

    const float mid = 0.5f * (near_t + far_t);
    float clearance = FLT_MAX;
    for (int i = 0; i < 3; ++i)
    {
        const float lateral = std::sqrt(std::max(0.0f, 1.0f - step[i] * step[i]));
        if (lateral < k_lateral_floor)
            continue;
        const float at    = local[i] + step[i] * mid;
        const float slack = std::max(0.0f, std::min(at - box.lo[i], box.hi[i] - at));
        clearance         = std::min(clearance, slack / lateral);
    }
    result.clearance = clearance == FLT_MAX ? 0.0f : clearance;
    return result;
}

int latticePoints(const Box &box, int level, Vector out[k_max_points])
{
    if (!box.valid)
        return 0;

    const Vector center = (box.lo + box.hi) * 0.5f;
    const Vector half   = (box.hi - box.lo) * 0.5f;
    int count           = 0;

    auto push = [&](float a, float b, float c)
    {
        if (count >= k_max_points)
            return;
        const float x  = center.x + a * half.x;
        const float y  = center.y + b * half.y;
        const float z  = center.z + c * half.z;
        Vector world   = box.origin + box.axis[0] * x + box.axis[1] * y + box.axis[2] * z;
        if (!finiteVec(world))
            return;
        out[count++] = world;
    };

    push(0.0f, 0.0f, 0.0f);
    if (level <= 0)
        return count;

    const float inner = level >= 2 ? 0.50f : 0.55f;
    for (auto const &d : k_axis_dirs)
        push(d[0] * inner, d[1] * inner, d[2] * inner);
    if (level <= 1)
        return count;

    for (auto const &d : k_axis_dirs)
        push(d[0] * 0.85f, d[1] * 0.85f, d[2] * 0.85f);
    for (int corner = 0; corner < 8; ++corner)
        push((corner & 1) ? 0.60f : -0.60f, (corner & 2) ? 0.60f : -0.60f, (corner & 4) ? 0.60f : -0.60f);
    return count;
}

int rankCandidates(const Box &box, const Vector &eye, const Vector &compensation, int level, Candidate out[k_max_points])
{
    Vector points[k_max_points];
    const int generated = latticePoints(box, level, points);
    if (generated <= 0)
        return 0;

    const Vector probe_origin = eye - compensation;
    int count                 = 0;
    for (int i = 0; i < generated; ++i)
    {
        const Vector point = points[i] + compensation;
        Vector dir         = point - eye;
        const float dist   = dir.NormalizeInPlace();
        if (!(dist > 1.0f) || !std::isfinite(dist))
            continue;
        const Probe probe = probeBox(box, probe_origin, dir);
        if (!probe.hit)
            continue;
        out[count].point     = point;
        out[count].direction = dir;
        out[count].clearance = probe.clearance;
        out[count].distance  = dist;
        ++count;
    }

    for (int i = 1; i < count; ++i)
    {
        const Candidate carry = out[i];
        int j                 = i - 1;
        while (j >= 0 && out[j].clearance < carry.clearance)
        {
            out[j + 1] = out[j];
            --j;
        }
        out[j + 1] = carry;
    }
    return count;
}

Impact firstImpact(CachedEntity *ent, const Vector &origin, const Vector &dir)
{
    Impact best;
    best.enter = FLT_MAX;
    if (!ent || CE_BAD(ent))
        return best;

    const Layout *layout = layoutFor(ent);
    const int count      = ent->hitboxes.GetNumHitboxes();
    for (int i = 0; i < count; ++i)
    {
        if (layout && i < layout->count && !((layout->solid_mask >> i) & 1ULL))
            continue;
        Box box;
        if (!resolveBox(ent, i, box))
            continue;
        const Probe probe = probeBox(box, origin, dir);
        if (!probe.hit || probe.enter >= best.enter)
            continue;
        best.hitbox    = i;
        best.clearance = probe.clearance;
        best.enter     = probe.enter;
        best.hit       = true;
    }
    if (!best.hit)
        best.enter = 0.0f;
    else if (layout)
        best.head = best.hitbox < layout->count && ((layout->head_mask >> best.hitbox) & 1ULL);
    else if (auto *cached = ent->hitboxes.GetHitbox(best.hitbox))
        best.head = cached->bbox && cached->bbox->group == k_hitgroup_head;
    return best;
}

static_assert(k_pose_boxes >= CACHE_MAX_HITBOXES, "pose boxes must cover every cached hitbox");

static constexpr int k_bone_mask_all              = 0x7FF00;
static constexpr unsigned char k_specified_bounds = 3;
static constexpr float k_surround_inset           = 0.25f;

static lazy_netvar nv_surround_type{ "DT_BaseEntity", "m_Collision", "m_nSurroundType" };
static lazy_netvar nv_surround_mins{ "DT_BaseEntity", "m_Collision", "m_vecSpecifiedSurroundingMins" };
static lazy_netvar nv_surround_maxs{ "DT_BaseEntity", "m_Collision", "m_vecSpecifiedSurroundingMaxs" };

int samplePoses(CachedEntity *ent, Pose out[k_phase_samples])
{
    for (int s = 0; s < k_phase_samples; ++s)
    {
        out[s].count = 0;
        out[s].valid = false;
    }
    if (!ent || CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || !g_IModelInfo)
        return 0;
    IClientEntity *raw   = RAW_ENT(ent);
    const model_t *model = EntGetModel(raw);
    studiohdr_t *hdr     = model ? g_IModelInfo->GetStudiomodel(model) : nullptr;
    if (!hdr || hdr->numbones <= 0 || hdr->numbones > MAXSTUDIOBONES)
        return 0;
    const int set_id = CE_INT(ent, netvar.iHitboxSet);
    if (set_id < 0 || set_id >= hdr->numhitboxsets)
        return 0;
    mstudiohitboxset_t *set = hdr->pHitboxSet(set_id);
    if (!set || set->numhitboxes <= 0)
        return 0;

    static matrix3x4_t bones[MAXSTUDIOBONES];
    const int boxes   = std::min(set->numhitboxes, k_pose_boxes);
    const float time  = hitbox_cache::BoneSetupTime(ent);
    const float cycle = setupbones_reconst::MainCycle(raw);
    int built         = 0;
    for (int s = 0; s < k_phase_samples; ++s)
    {
        float sample = cycle + (float) s / (float) k_phase_samples;
        sample -= std::floor(sample);
        if (!setupbones_reconst::SetupBonesAtCycle(raw, bones, k_bone_mask_all, time, sample))
            continue;
        Pose &pose = out[s];
        for (int i = 0; i < boxes; ++i)
        {
            const mstudiobbox_t *bbox = set->pHitbox(i);
            if (!bbox || bbox->bone < 0 || bbox->bone >= hdr->numbones || !boxFromMatrix(bbox, bones[bbox->bone], pose.box[i]))
                pose.box[i].valid = false;
        }
        pose.count = boxes;
        pose.valid = true;
        ++built;
    }
    return built;
}

static Impact firstImpactMasked(const Pose &pose, int limit, uint64_t solid_mask, uint64_t head_mask, const Vector &origin, const Vector &dir)
{
    Impact best;
    if (!pose.valid)
        return best;
    best.enter      = FLT_MAX;
    const int count = std::min(std::min(pose.count, limit), k_pose_boxes);
    for (int i = 0; i < count; ++i)
    {
        if (!((solid_mask >> i) & 1ULL) || !pose.box[i].valid)
            continue;
        const Probe probe = probeBox(pose.box[i], origin, dir);
        if (!probe.hit || probe.enter >= best.enter)
            continue;
        best.hitbox    = i;
        best.clearance = probe.clearance;
        best.enter     = probe.enter;
        best.hit       = true;
    }
    if (!best.hit)
        best.enter = 0.0f;
    else
        best.head = (head_mask >> best.hitbox) & 1ULL;
    return best;
}

static Coverage coverageMasked(const Pose poses[], int count, int limit, uint64_t solid_mask, uint64_t head_mask, const Vector &origin, const Vector &dir)
{
    Coverage out;
    out.clearance = FLT_MAX;
    for (int s = 0; s < count; ++s)
    {
        if (!poses[s].valid)
            continue;
        ++out.total;
        const Impact impact = firstImpactMasked(poses[s], limit, solid_mask, head_mask, origin, dir);
        if (!impact.hit || !impact.head)
            continue;
        out.enter     = out.covered ? std::min(out.enter, impact.enter) : impact.enter;
        out.clearance = std::min(out.clearance, impact.clearance);
        ++out.covered;
    }
    if (!out.covered)
        out.clearance = 0.0f;
    return out;
}

Impact firstImpactIn(CachedEntity *ent, const Pose &pose, const Vector &origin, const Vector &dir)
{
    const Layout *layout = layoutFor(ent);
    if (!layout)
        return Impact{};
    return firstImpactMasked(pose, layout->count, layout->solid_mask, layout->head_mask, origin, dir);
}

Coverage headCoverage(CachedEntity *ent, const Pose poses[], int count, const Vector &origin, const Vector &dir)
{
    const Layout *layout = layoutFor(ent);
    if (!layout)
        return Coverage{};
    return coverageMasked(poses, count, layout->count, layout->solid_mask, layout->head_mask, origin, dir);
}

bool surroundBox(CachedEntity *ent, const Vector &origin, Vector &mins, Vector &maxs)
{
    if (!ent || CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || !finiteVec(origin))
        return false;
    if (!nv_surround_type || !nv_surround_mins || !nv_surround_maxs)
        return false;
    IClientEntity *raw = RAW_ENT(ent);
    if (NET_BYTE(raw, nv_surround_type) != k_specified_bounds)
        return false;
    const Vector lo = NET_VECTOR(raw, nv_surround_mins);
    const Vector hi = NET_VECTOR(raw, nv_surround_maxs);
    if (!finiteVec(lo) || !finiteVec(hi))
        return false;
    for (int i = 0; i < 3; ++i)
        if (!(hi[i] - lo[i] > 4.0f * k_surround_inset))
            return false;
    mins = origin + lo;
    maxs = origin + hi;
    return true;
}

static bool segmentCrossesBox(const Vector &lo, const Vector &hi, const Vector &from, const Vector &dir, float length)
{
    if (!finiteVec(from) || !finiteVec(dir) || !(length > 0.0f))
        return false;
    float near_t = 0.0f;
    float far_t  = length;
    for (int i = 0; i < 3; ++i)
    {
        if (std::fabs(dir[i]) < k_axis_epsilon)
        {
            if (from[i] < lo[i] || from[i] > hi[i])
                return false;
            continue;
        }
        float t0 = (lo[i] - from[i]) / dir[i];
        float t1 = (hi[i] - from[i]) / dir[i];
        if (t0 > t1)
            std::swap(t0, t1);
        near_t = std::max(near_t, t0);
        far_t  = std::min(far_t, t1);
        if (near_t > far_t)
            return false;
    }
    return true;
}

bool crossesSurround(CachedEntity *ent, const Vector &box_origin, const Vector &from, const Vector &dir, float length)
{
    Vector lo, hi;
    if (!surroundBox(ent, box_origin, lo, hi))
        return true;
    const Vector inset(k_surround_inset, k_surround_inset, k_surround_inset);
    return segmentCrossesBox(lo + inset, hi - inset, from, dir, length);
}

float targetSpeed(CachedEntity *ent)
{
    if (!ent || CE_BAD(ent) || !velocity::EstimateAbsVelocity)
        return 0.0f;
    Vector vel{ 0.0f, 0.0f, 0.0f };
    velocity::EstimateAbsVelocity(RAW_ENT(ent), vel);
    if (!finiteVec(vel))
        return 0.0f;
    const float speed = vel.Length2D();
    return std::isfinite(speed) ? speed : 0.0f;
}

static int vtableSlotFromCall(const char *sig, int disp_offset)
{
    auto *code = reinterpret_cast<const std::uint8_t *>(gSignatures.GetClientSignature(sig));
    if (!code)
        return -1;
    int disp = 0;
    std::memcpy(&disp, code + disp_offset, sizeof(disp));
    if (disp <= 0 || disp % (int) sizeof(void *) != 0 || disp / (int) sizeof(void *) >= k_vtable_scan_limit)
        return -1;
    return disp / (int) sizeof(void *);
}

static float weaponSpread(IClientEntity *weapon, int class_id)
{
    static int slot = -2;
    static void *base = nullptr;
    if (slot == -2)
    {
        slot = vtableSlotFromCall(sigs::tf_weapon_base_gun_fire_bullet, k_fire_bullet_spread_disp);
        base = reinterpret_cast<void *>(gSignatures.GetClientSignature(sigs::tf_weapon_base_gun_get_bullet_spread));
        logging::Info("aimcore: GetWeaponSpread vtable slot %d base %p", slot, base);
    }
    auto **vt = *reinterpret_cast<void ***>(weapon);
    if (!vt || !base)
        return -1.0f;
    float cone = -1.0f;
    if (slot >= 0 && (vt[slot] == base || class_is(class_id, CL_CLASS(CTFMinigun), CL_CLASS(CTFRevolver))))
    {
        typedef float (*fn_t)(IClientEntity *);
        cone = vfunc<fn_t>(weapon, slot, 0)(weapon);
    }
    else if (slot < 0 && !class_is(class_id, CL_CLASS(CTFMinigun), CL_CLASS(CTFRevolver)) && re::C_TFWeaponBase::WeaponVtableSlot(weapon, sigs::tf_weapon_base_gun_get_bullet_spread, -1) >= 0)
        cone = re::C_TFWeaponBaseGun::GetWeaponSpread(weapon);
    if (!std::isfinite(cone) || cone < 0.0f)
        return -1.0f;
    return cone;
}

static int weaponDamageType(IClientEntity *weapon)
{
    static int slot = -1;
    if (slot < 0)
        slot = re::C_TFWeaponBase::WeaponVtableSlot(weapon, sigs::tf_weapon_base_get_damage_type, -1);
    if (slot < 0)
        return 0;
    typedef int (*fn_t)(IClientEntity *);
    return vfunc<fn_t>(weapon, slot, 0)(weapon);
}

static bool fixedSpreadEnabled(IClientEntity *weapon)
{
    typedef bool (*fn_t)(IClientEntity *);
    static auto fn = reinterpret_cast<fn_t>(gSignatures.GetClientSignature(sigs::tf_fixed_weapon_spreads));
    if (!fn || !g_pGameRules)
        return false;
    return fn(weapon);
}

static WeaponData_t *weaponModeData(IClientEntity *weapon)
{
    WeaponData_t *data = GetWeaponData(weapon);
    if (!data)
        return nullptr;
    const auto mode_off = weapon_layout::weapon_mode();
    if (!mode_off)
        return data;
    const int mode = *reinterpret_cast<const int *>(uintptr_t(weapon) + mode_off);
    if (mode < 0 || mode >= k_max_weapon_modes)
        return data;
    return data + mode;
}

static bool isSniperRifle(int class_id)
{
    return class_is(class_id, CL_CLASS(CTFSniperRifle), CL_CLASS(CTFSniperRifleDecap), CL_CLASS(CTFSniperRifleClassic));
}

static int penetrationType(IClientEntity *weapon, int class_id)
{
    const bool sniper = isSniperRifle(class_id);
    if (sniper && NET_FLOAT(weapon, netvar.flChargedDamage) >= k_full_charge_damage && ATTRIB_HOOK_FLOAT(0.0f, "sniper_penetrate_players_when_charged", weapon, nullptr, true) > 0.0f)
        return penetrate_all_players;
    if (ATTRIB_HOOK_FLOAT(0.0f, "projectile_penetration", weapon, nullptr, true) > 0.0f)
        return penetrate_all_players;
    if (sniper)
        return ATTRIB_HOOK_FLOAT(0.0f, "jarate_duration", weapon, nullptr, true) > 0.0f ? penetrate_nonburning_team : penetrate_my_team;
    return penetrate_none;
}

Bullet localBullet()
{
    Bullet out;
    if (CE_BAD(LOCAL_E) || CE_BAD(LOCAL_W) || g_pLocalPlayer->weapon_mode != weapon_hitscan)
        return out;

    IClientEntity *weapon = RAW_ENT(LOCAL_W);
    WeaponData_t *data    = weaponModeData(weapon);
    if (!data)
        return out;

    if (std::isfinite(data->m_flRange) && data->m_flRange > 0.0f)
        out.range = data->m_flRange;
    out.reach = out.range + k_miss_extension;

    const int class_id = LOCAL_W->m_iClassID();
    const float cone   = weaponSpread(weapon, class_id);
    if (cone < 0.0f)
        return out;

    const int base_bullets = data->m_nBulletsPerShot;
    const int bullets      = (int) ATTRIB_HOOK_FLOAT((float) base_bullets, "mult_bullets_per_shot", weapon, nullptr, true);
    out.bullets            = std::max(1, bullets);
    out.cone               = cone;
    out.penetration        = penetrationType(weapon, class_id);
    out.corrected          = hacks::tf2::nospread::shouldNoSpread(false);
    out.valid              = true;

    if (base_bullets > 1 && (weaponDamageType(weapon) & k_dmg_buckshot) && fixedSpreadEnabled(weapon))
    {
        out.fixed      = true;
        out.error_cone = out.bullets > k_fixed_pattern_max ? out.cone * k_fixed_pattern_jitter : 0.0f;
        return out;
    }

    out.error_cone   = out.cone;
    const float last = NET_FLOAT(weapon, netvar.flLastFireTime);
    const float idle = g_GlobalVars ? g_GlobalVars->curtime - last : 0.0f;
    const bool quiet = out.bullets == 1 ? idle > k_single_quiet_time : idle > k_multi_quiet_time;
    if (!quiet)
        return out;
    const float first_shot = ATTRIB_HOOK_FLOAT(0.0f, "mult_spread_scale_first_shot", weapon, nullptr, true);
    if (first_shot == 0.0f)
    {
        out.perfect    = true;
        out.error_cone = 0.0f;
    }
    else if (std::isfinite(first_shot))
        out.error_cone = out.cone * std::fabs(first_shot) / k_default_spread_half;
    return out;
}

Error errorBudget(CachedEntity *target, float distance, const Bullet &bullet, int stale_ticks, const ErrorTuning &tuning)
{
    Error out;
    out.user = std::max(0.0f, tuning.user);

    if (!bullet.corrected && bullet.error_cone > 0.0f && distance > 0.0f)
    {
        const bool random_pellets = !bullet.fixed && !bullet.perfect && bullet.bullets > 1;
        const float relief        = random_pellets ? 1.0f / std::sqrt((float) bullet.bullets) : 1.0f;
        const float confidence    = std::max(0.0f, tuning.spread_confidence);
        out.spread                = bullet.error_cone * distance * confidence * relief;
    }

    const float speed = targetSpeed(target);
    out.animation     = std::max(0.0f, tuning.animation_base) + std::max(0.0f, tuning.animation_speed) * (speed / k_speed_unit);
    if (stale_ticks > 0)
        out.position = std::max(0.0f, tuning.compensation) * speed * TICKS_TO_TIME(stale_ticks);

    const float combined = std::sqrt(out.spread * out.spread + out.animation * out.animation + out.position * out.position);
    out.required         = std::isfinite(combined) ? combined + out.user : out.user;
    return out;
}

class BulletFilter : public ITraceFilter
{
public:
    IClientEntity *self{ nullptr };
    IClientEntity *target{ nullptr };
    int self_idx{ -1 };
    int self_team{ 0 };
    int penetration{ penetrate_none };
    bool pass_target{ true };

    bool ShouldHitEntity(IHandleEntity *handle, int mask) override
    {
        if (!handle)
            return false;
        IClientEntity *entity = asClientEntity(handle);
        if (!entity)
            return true;
        if (entity == self)
            return false;
        if (entity == target)
            return !pass_target;

        ClientClass *clazz = EntClientClass(entity);
        if (!clazz)
            return true;
        const int cid = clazz->m_ClassID;
        if (class_is(cid, CL_CLASS(CFuncRespawnRoomVisualizer), CL_CLASS(CFuncAreaPortalWindow)))
            return false;

        const int idx = EntIndex(entity);
        if (idx < 0)
            return false;
        CachedEntity *other = (idx > 0 && IDX_GOOD(idx)) ? ENTITY(idx) : nullptr;
        if (other && CE_VALID(other) && netvar.m_hOwnerEntity && self_idx > 0 && HandleToIDX(NET_INT(entity, netvar.m_hOwnerEntity)) == self_idx)
            return false;

        const bool known   = other && CE_VALID(other);
        const int type     = known ? other->m_Type() : ENTITY_GENERIC;
        const bool combat  = type == ENTITY_PLAYER || type == ENTITY_BUILDING || type == ENTITY_NPC;
        const bool teammate = known && other->m_iTeam() == self_team;

        switch (penetration)
        {
        case penetrate_my_team:
            if (!combat)
                return isBrushModel(entity);
            return !teammate;
        case penetrate_all_players:
            if (!combat)
                return isBrushModel(entity);
            return type != ENTITY_PLAYER;
        case penetrate_nonburning_team:
            if (!combat)
                return isBrushModel(entity);
            if (type == ENTITY_PLAYER && teammate && !HasCondition<TFCond_OnFire>(other))
                return false;
            return true;
        default:
            if (cid == CL_CLASS(CTFMedigunShield))
                return !teammate;
            return true;
        }
    }

    TraceType_t GetTraceType() const override
    {
        return TRACE_EVERYTHING;
    }

private:
    static IClientEntity *asClientEntity(IHandleEntity *handle)
    {
        IClientEntity *entity = g_IEntityList->GetClientEntityFromHandle(handle->GetRefEHandle());
        if (!entity || static_cast<IHandleEntity *>(entity) != handle)
            return nullptr;
        return entity;
    }

    static bool isBrushModel(IClientEntity *entity)
    {
        const model_t *model = EntGetModel(entity);
        if (!model || !g_IModelInfo)
            return false;
        const char *name = g_IModelInfo->GetModelName(model);
        if (!name || !*name)
            return false;
        if (name[0] == '*')
            return true;
        const std::size_t len = std::strlen(name);
        return len > 4 && strcasecmp(name + len - 4, ".bsp") == 0;
    }
};

static BulletFilter bullet_filter;

static void armFilter(CachedEntity *target, const Bullet &bullet, bool pass_target)
{
    bullet_filter.self        = RAW_ENT(LOCAL_E);
    bullet_filter.self_idx    = LOCAL_E->m_IDX;
    bullet_filter.self_team   = LOCAL_E->m_iTeam();
    bullet_filter.target      = target ? RAW_ENT(target) : nullptr;
    bullet_filter.penetration = bullet.penetration;
    bullet_filter.pass_target = pass_target;
}

bool shotPathClear(CachedEntity *target, const Vector &from, const Vector &to, const Bullet &bullet)
{
    if (CE_BAD(LOCAL_E) || !target || CE_BAD(target) || !finiteVec(from) || !finiteVec(to))
        return false;
    if (from.DistTo(to) > bullet.reach)
        return false;
    armFilter(target, bullet, true);
    trace_t tr{};
    Ray_t ray;
    ray.Init(from, to);
    g_ITrace->TraceRay(ray, k_bullet_mask, &bullet_filter, &tr);
    return !tr.startsolid && tr.fraction >= 1.0f;
}

bool shotLandsOn(CachedEntity *target, const Vector &from, const Vector &dir, const Bullet &bullet)
{
    if (CE_BAD(LOCAL_E) || !target || CE_BAD(target) || !finiteVec(from) || !finiteVec(dir))
        return false;
    armFilter(target, bullet, false);
    trace_t tr{};
    Ray_t ray;
    ray.Init(from, from + dir * bullet.reach);
    g_ITrace->TraceRay(ray, k_bullet_mask, &bullet_filter, &tr);
    return !tr.startsolid && (IClientEntity *) tr.m_pEnt == RAW_ENT(target);
}

bool meleeSwingHits(const Vector &angles, IClientEntity *target, Vector *impact)
{
    if (!target || CE_BAD(LOCAL_E) || CE_BAD(LOCAL_W))
        return false;
    if (!finiteVec(angles))
        return false;

    Vector &eye_angles    = re::C_BasePlayer::GetEyeAngles(RAW_ENT(LOCAL_E));
    const Vector original = eye_angles;
    eye_angles            = angles;

    trace_t tr{};
    const bool swung = re::C_TFWeaponBaseMelee::DoSwingTrace(RAW_ENT(LOCAL_W), &tr);

    eye_angles = original;

    if (!swung || (IClientEntity *) tr.m_pEnt != target)
        return false;
    if (impact)
        *impact = tr.endpos;
    return true;
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::LevelInit, clearLayouts, "aimcore_levelinit");
        EC::Register(EC::LevelShutdown, clearLayouts, "aimcore_levelshutdown");
    });
} // namespace aimcore
