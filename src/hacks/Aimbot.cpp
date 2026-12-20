/*
 * HAimbot.cpp
 *
 *  Created on: Oct 9, 2016
 *      Author: nullifiedcat
 */

#include "lagcomp.hpp"
#include "movesim.hpp"
#include "projsolve.hpp"
#include "hacks/Keybinds.hpp"
#include <hacks/Aimbot.hpp>
#include <hacks/CatBot.hpp>
#include <hacks/AntiAim.hpp>
#include <hacks/ESP.hpp>
#include <hacks/Backtrack.hpp>
#include <PlayerTools.hpp>
#include <settings/Bool.hpp>
#include "common.hpp"
#include <targethelper.hpp>
#include "MiscTemporary.hpp"
#include "hitrate.hpp"
#include "FollowBot.hpp"
#include "Warp.hpp"
#include "AntiCheatBypass.hpp"
#include "NavBot.hpp"
#include "velocity.hpp"
#include "hacks/AutoRocketJump.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace hacks::shared::aimbot
{
static settings::Boolean normal_enable{ "aimbot.enable", "false" };
static settings::Button aimkey{ "aimbot.aimkey.button", "<null>" };
static settings::Int aimkey_mode{ "aimbot.aimkey.mode", "1" };
static settings::Boolean autoshoot{ "aimbot.autoshoot", "1" };
static settings::Boolean autoreload{ "aimbot.autoshoot.activate-heatmaker", "false" };
static settings::Boolean autoshoot_disguised{ "aimbot.autoshoot-disguised", "1" };
static settings::Boolean multipoint{ "aimbot.multipoint", "0" };
static settings::Int vischeck_hitboxes{ "aimbot.vischeck-hitboxes", "0" };
static settings::Int hitbox_mode{ "aimbot.hitbox-mode", "2" };
static settings::Float normal_fov{ "aimbot.fov", "0" };
static settings::Int priority_mode{ "aimbot.priority-mode", "0" };
static settings::Boolean wait_for_charge{ "aimbot.wait-for-charge", "0" };
static settings::Boolean wait_for_headshot{ "aimbot.wait-for-headshot", "0" };
static settings::Boolean extinguish_team{ "aimbot.extinguish-team", "0" };
static settings::Boolean prefer_medics{ "aimbot.prefer-medics", "0" };

static settings::Boolean silent{ "aimbot.silent", "1" };
static settings::Boolean target_lock{ "aimbot.lock-target", "false" };
#if ENABLE_VISUALS
static settings::Boolean assistance_only{ "aimbot.assistance.only", "0" };
#endif
static settings::Int hitbox{ "aimbot.hitbox", "0" };
static settings::Boolean zoomed_only{ "aimbot.zoomed-only", "1" };
static settings::Boolean only_can_shoot{ "aimbot.can-shoot-only", "1" };

static settings::Boolean extrapolate{ "aimbot.extrapolate", "0" };
static settings::Int normal_slow_aim{ "aimbot.slow", "0" };
static settings::Int miss_chance{ "aimbot.miss-chance", "0" };

static settings::Boolean projectile_aimbot{ "aimbot.projectile.enable", "true" };
static settings::Float proj_gravity{ "aimbot.projectile.gravity", "0" };
static settings::Float proj_speed{ "aimbot.projectile.speed", "0" };
static settings::Float proj_start_vel{ "aimbot.projectile.initial-velocity", "0" };
static settings::Float bow_autoshoot{ "aimbot.projectile.huntsman-autoshoot", "0" };
static settings::Float sticky_autoshoot{ "aimbot.projectile.sticky-autoshoot", "0.5" };

static settings::Boolean proj_solver{ "aimbot.projectile.solver", "true" };
static settings::Int proj_strafe{ "aimbot.projectile.strafe", "1" };
static settings::Float proj_max_time{ "aimbot.projectile.max-time", "1.5" };
static settings::Boolean proj_splash{ "aimbot.projectile.splash", "true" };
static settings::Int proj_budget{ "aimbot.projectile.solve-budget", "6" };

static settings::Boolean aimbot_debug{ "aimbot.debug", "0" };

static settings::Boolean auto_spin_up{ "aimbot.auto.spin-up", "0" };
static settings::Float rev_distance{ "aimbot.rev.distance", "1500.0" };
static settings::Boolean minigun_tapfire{ "aimbot.auto.tapfire", "false" };
static settings::Boolean auto_zoom{ "aimbot.auto.zoom", "0" };
static settings::Boolean auto_unzoom{ "aimbot.auto.unzoom", "0" };
static settings::Int zoom_distance{ "aimbot.zoom.distance", "1250" };

static settings::Boolean backtrack_aimbot{ "aimbot.backtrack", "0" };
static settings::Boolean backtrack_last_tick_only{ "aimbot.backtrack.only-last-tick", "true" };
static settings::Boolean backtrack_vischeck_all{ "aimbot.backtrack.vischeck-all", "0" };
static bool force_backtrack_aimbot = false;

static settings::Float max_range{ "aimbot.target.max-range", "4096" };
static settings::Boolean ignore_vaccinator{ "aimbot.target.ignore-vaccinator", "1" };
static settings::Boolean ignore_deadringer{ "aimbot.target.ignore-deadringer", "1" };
static settings::Boolean buildings_sentry{ "aimbot.target.sentry", "1" };
static settings::Boolean buildings_other{ "aimbot.target.other-buildings", "1" };
static settings::Boolean npcs{ "aimbot.target.npcs", "1" };
static settings::Boolean stickybot{ "aimbot.target.stickybomb", "0" };
static settings::Boolean rageonly{ "aimbot.target.ignore-non-rage", "0" };
static settings::Int teammates{ "aimbot.target.teammates", "0" };
static settings::Boolean ignore_cloak{ "aimbot.target.ignore-cloaked-spies", "1" };

static settings::Int specmode{ "aimbot.spectator-mode", "0" };
static settings::Boolean specenable{ "aimbot.spectator.enable", "0" };
static settings::Float specfov{ "aimbot.spectator.fov", "0" };
static settings::Int specslow{ "aimbot.spectator.slow", "0" };

settings::Boolean engine_projpred{ "aimbot.debug.engine-pp", "1" };

#if ENABLE_VISUALS
static settings::Boolean fov_draw{ "aimbot.fov-circle.enable", "0" };
static settings::Float fovcircle_opacity{ "aimbot.fov-circle.opacity", "0.7" };
#endif

static int slow_aim = 0;
static float fov    = 0.0f;
static bool enable  = false;

static bool projectile_mode        = false;
static bool projectile_required    = false;
static float cur_proj_speed        = 0.0f;
static float cur_proj_grav         = 0.0f;
static float cur_proj_start_vel    = 0.0f;
static bool should_backtrack_cache = false;
static projsolve::Model proj_model{};

static aim_target target_last;
static bool aimed_this_tick = false;
static bool slow_can_shoot  = false;
static int tapfire_delay    = 0;

#if ENABLE_VISUALS
struct draw_state
{
    bool has_target{ false };
    Vector aim_position{ 0.0f, 0.0f, 0.0f };
    Vector target_origin{ 0.0f, 0.0f, 0.0f };
    rgba_t target_color{ colors::white };
    std::vector<Vector> arc{};
    float stamp{ 0.0f };
};

static draw_state draw_live;
static draw_state draw_snapshot;
static std::mutex draw_mutex;

static int prev_mouse_x = 0, prev_mouse_y = 0;
static int cur_mouse_x = 0, cur_mouse_y = 0;
static float last_mouse_check = 0.0f;
static float stop_moving_time = 0.0f;
#endif

static constexpr unsigned BULLET_MASK     = MASK_SOLID | CONTENTS_HITBOX;
static constexpr float BULLET_RANGE       = 8192.0f;
static constexpr int HITSCAN_TRACE_BUDGET = 32;
static constexpr int MAX_HITBOX_POINTS    = 15;
static constexpr float MIN_POINT_SCALE    = 0.1f;
static constexpr float MAX_POINT_SCALE    = 0.95f;
static constexpr int SCAN_BUDGET_HITSCAN  = 64;
static constexpr float FOV_PREGATE_MARGIN = 12.0f;
static constexpr float PROJ_POINT_MARGIN  = 8.0f;
static constexpr float PROJ_SPLASH_MARGIN = 24.0f;
static constexpr float DRAW_STALE_TIME    = 0.5f;
static constexpr int BODY_HITBOX_ORDER[]  = { hitbox_t::spine_2, hitbox_t::spine_1, hitbox_t::spine_3, hitbox_t::spine_0, hitbox_t::pelvis, hitbox_t::head, hitbox_t::upperArm_L, hitbox_t::upperArm_R, hitbox_t::hip_L, hitbox_t::hip_R, hitbox_t::knee_L, hitbox_t::knee_R, hitbox_t::foot_L, hitbox_t::foot_R, hitbox_t::lowerArm_L, hitbox_t::lowerArm_R, hitbox_t::hand_L, hitbox_t::hand_R };
static constexpr float FACE_DIRECTIONS[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

static settings::Float multipoint_scale{ "aimbot.multipoint.scale", "0.75" };

Vector predictEntity(aim_target &target);
static aim_target getTarget(CachedEntity *entity);
static void doSlowAim(Vector &input_angle);
static void doAutoshoot(aim_target target = {});
static bool aim(aim_target target);

static float effectiveTargetingRange()
{
    if (CE_BAD(LOCAL_W))
        return (float) max_range;
    if (GetWeaponMode() == weapon_melee)
        return (float) re::C_TFWeaponBaseMelee::GetSwingRange(RAW_ENT(LOCAL_W));
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFFlameThrower))
        return 310.0f;
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFWeaponFlameBall))
        return 512.0f;
    return (float) max_range;
}

static bool isHitboxMedium(int hb)
{
    switch (hb)
    {
    case hitbox_t::pelvis:
    case hitbox_t::spine_0:
    case hitbox_t::spine_1:
    case hitbox_t::spine_2:
    case hitbox_t::spine_3:
        return true;
    default:
        return false;
    }
}

static bool playerTeamCheck(CachedEntity *entity)
{
    if ((int) teammates == 2 || (entity->m_bEnemy() && !teammates) || (!entity->m_bEnemy() && teammates) || (CE_GOOD(LOCAL_W) && LOCAL_W->m_iClassID() == CL_CLASS(CTFCrossbow) && entity->m_iHealth() < entity->m_iMaxHealth()))
        return true;
    if (extinguish_team && !entity->m_bEnemy() && HasCondition<TFCond_OnFire>(entity) && CE_GOOD(LOCAL_W) && ATTRIB_HOOK_FLOAT(0.0f, "jarate_duration", RAW_ENT(LOCAL_W), nullptr, true) > 0.0f)
        return true;
    return false;
}

static bool carryingHeatmaker()
{
    return CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 752;
}

static bool headshotMatters()
{
    if (CE_BAD(LOCAL_W))
        return false;
    if (g_pLocalPlayer->holding_sniper_rifle)
        return CanHeadshot();
    return IsAmbassador(LOCAL_W) && AmbassadorCanHeadshot();
}

static bool isGrounded(CachedEntity *ent)
{
    return (CE_INT(ent, netvar.iFlags) & FL_ONGROUND) != 0;
}

static bool wantsSplash(int class_id)
{
    return is_rocket(class_id) || class_is(class_id, CL_CLASS(CTFPipebombLauncher), CL_CLASS(CTFGrenadeLauncher), CL_CLASS(CTFCannon));
}

static int notVisibleHitbox(CachedEntity *target, int preferred)
{
    if (target->hitboxes.VisibilityCheck(preferred))
        return preferred;
    return hitbox_t::spine_1;
}

static int autoHitbox(CachedEntity *target)
{
    int preferred     = hitbox_t::spine_1;
    int target_health = target->m_iHealth();
    int ci            = LOCAL_W->m_iClassID();

    const bool wait_hs_sniper = wait_for_headshot && g_pLocalPlayer->holding_sniper_rifle && g_pLocalPlayer->bZoomed && CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) != 230;
    if (CanHeadshot() || wait_hs_sniper)
    {
        float cdmg = CE_FLOAT(LOCAL_W, netvar.flChargedDamage);
        float bdmg = 50.0f;
        if (carryingHeatmaker())
        {
            bdmg = (bdmg * 0.80f) - 1.0f;
            cdmg = (cdmg * 0.80f) - 1.0f;
        }
        if (HasCondition<TFCond_UberBulletResist>(target))
        {
            bdmg = (bdmg * 0.25f) - 1.0f;
            cdmg = (cdmg * 0.25f) - 1.0f;
        }
        else if (HasCondition<TFCond_SmallBulletResist>(target))
        {
            bdmg = (bdmg * 0.90f) - 1.0f;
            cdmg = (cdmg * 0.90f) - 1.0f;
        }
        else if (IsPlayerInvisible(target))
        {
            bdmg = (bdmg * 0.80f) - 1.0f;
            cdmg = (cdmg * 0.80f) - 1.0f;
        }
        if (std::floor(cdmg) >= target_health || IsPlayerCritBoosted(g_pLocalPlayer->entity) || (target_health <= std::floor(bdmg) && target_health <= 150))
            return hitbox_t::spine_1;
        return hitbox_t::head;
    }

    if (ci == CL_CLASS(CTFCompoundBow))
    {
        float begincharge = CE_FLOAT(g_pLocalPlayer->weapon(), netvar.flChargeBeginTime);
        float charge      = g_GlobalVars->curtime - begincharge;
        int damage        = std::floor(50.0f + 70.0f * fminf(1.0f, charge));
        return damage >= target_health ? hitbox_t::spine_1 : hitbox_t::head;
    }

    if (IsAmbassador(g_pLocalPlayer->weapon()))
    {
        if (target_health <= 18 || IsPlayerCritBoosted(g_pLocalPlayer->entity) || target->m_flDistance() > 1200.0f)
            return hitbox_t::spine_1;
        if (AmbassadorCanHeadshot() || wait_for_headshot)
            return hitbox_t::head;
    }
    else if (ci == CL_CLASS(CTFPipebombLauncher) || is_rocket(ci))
    {
        if (isGrounded(target))
            preferred = notVisibleHitbox(target, hitbox_t::foot_L);
    }
    return preferred;
}

static int closestHitbox(CachedEntity *target)
{
    int closest       = -1;
    float closest_fov = 256.0f;
    for (int i = 0; i < target->hitboxes.GetNumHitboxes(); ++i)
    {
        auto *box = target->hitboxes.GetHitbox(i);
        if (!box)
            continue;
        float score = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, box->center);
        if (score < closest_fov || closest == -1)
        {
            closest     = i;
            closest_fov = score;
        }
    }
    return closest;
}

static int bestHitbox(CachedEntity *target)
{
    switch (*hitbox_mode)
    {
    case 0:
        return autoHitbox(target);
    case 1:
        return closestHitbox(target);
    case 2:
    {
        const int chosen = *hitbox;
        const int count  = target->hitboxes.GetNumHitboxes();
        if (chosen >= 0 && chosen < count)
            return chosen;
        if (hitbox_t::spine_1 < count)
            return hitbox_t::spine_1;
        if (count > 0)
            return 0;
        return -1;
    }
    default:
        break;
    }
    return -1;
}

static void updateShouldBacktrack(bool backtrack_available = true)
{
    if (!backtrack_available || hacks::tf2::backtrack::hasData() || projectile_mode || !(*backtrack_aimbot || force_backtrack_aimbot))
        should_backtrack_cache = false;
    else
        should_backtrack_cache = true;
}

static bool shouldBacktrack(CachedEntity *ent)
{
    if (!should_backtrack_cache)
        return false;
    if (ent && ent->m_Type() != ENTITY_PLAYER)
        return false;
    if (!tf2::backtrack::getGoodTicks(ent))
        return false;
    return true;
}

class FilterShot : public trace::FilterDefault
{
public:
    IClientEntity *target = nullptr;

    bool ShouldHitEntity(IHandleEntity *handle, int mask) override
    {
        if (handle && (IClientEntity *) handle == target)
            return false;
        return trace::FilterDefault::ShouldHitEntity(handle, mask);
    }
};

static FilterShot filter_shot;

struct box_hit
{
    int hitbox     = -1;
    float fraction = FLT_MAX;
    float depth    = 0.0f;
};

static bool rayEntersBox(const matrix3x4_t &bone, const mstudiobbox_t *box, const Vector &start, const Vector &delta, float &enter, float &exit)
{
    const Vector origin(bone[0][3], bone[1][3], bone[2][3]);
    const Vector relative = start - origin;
    float near_t = 0.0f, far_t = 1.0f;
    for (int axis = 0; axis < 3; ++axis)
    {
        const Vector column(bone[0][axis], bone[1][axis], bone[2][axis]);
        const float scale_sq = column.LengthSqr();
        if (scale_sq <= 0.0f)
            return false;
        const float local = relative.Dot(column) / scale_sq;
        const float step  = delta.Dot(column) / scale_sq;
        if (std::fabs(step) < 1e-9f)
        {
            if (local < box->bbmin[axis] || local > box->bbmax[axis])
                return false;
            continue;
        }
        float t0 = (box->bbmin[axis] - local) / step;
        float t1 = (box->bbmax[axis] - local) / step;
        if (t0 > t1)
            std::swap(t0, t1);
        near_t = std::max(near_t, t0);
        far_t  = std::min(far_t, t1);
        if (near_t > far_t)
            return false;
    }
    enter = near_t;
    exit  = far_t;
    return true;
}

static box_hit firstHitbox(CachedEntity *ent, const Vector &start, const Vector &delta)
{
    box_hit best;
    const int count = ent->hitboxes.GetNumHitboxes();
    for (int i = 0; i < count; ++i)
    {
        auto *hb = ent->hitboxes.GetHitbox(i);
        if (!hb || !hb->bbox)
            continue;
        const int bone = hb->bbox->bone;
        if (bone < 0 || bone >= (int) ent->hitboxes.bones.size())
            continue;
        float enter, exit;
        if (rayEntersBox(ent->hitboxes.bones[bone], hb->bbox, start, delta, enter, exit) && enter < best.fraction)
        {
            best.hitbox   = i;
            best.fraction = enter;
            best.depth    = exit - enter;
        }
    }
    return best;
}

static Vector entityVelocity(CachedEntity *ent)
{
    Vector vel{ 0.0f, 0.0f, 0.0f };
    if (!ent || CE_BAD(ent) || !velocity::EstimateAbsVelocity)
        return vel;
    velocity::EstimateAbsVelocity(RAW_ENT(ent), vel);
    if (!std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z))
        return { 0.0f, 0.0f, 0.0f };
    return vel;
}

static Vector aimCompensation(CachedEntity *ent)
{
    const Vector none{ 0.0f, 0.0f, 0.0f };
    if (!ent || CE_BAD(ent) || !current_user_cmd)
        return none;
    if (shouldBacktrack(ent))
        return none;
    int ticks;
    if (auto tick = lagcomp::tickFor(ent))
        ticks = lagcomp::residualFor(*tick);
    else
        ticks = lagcomp::staleTicks();
    if (ticks <= 0)
        return none;
    return entityVelocity(ent) * TICKS_TO_TIME(ticks);
}

static bool pathClear(CachedEntity *ent, const Vector &start, const Vector &end)
{
    trace_t tr{};
    Ray_t ray;
    ray.Init(start, end);
    filter_shot.SetSelf(RAW_ENT(LOCAL_E));
    filter_shot.target = RAW_ENT(ent);
    g_ITrace->TraceRay(ray, BULLET_MASK, &filter_shot, &tr);
    return !tr.startsolid && tr.fraction >= 1.0f;
}

static bool shotLands(CachedEntity *ent, const Vector &eye, const Vector &direction, int wanted, bool exact, int &budget, const Vector &comp)
{
    const Vector delta = direction * BULLET_RANGE;
    const box_hit hit  = firstHitbox(ent, eye - comp, delta);
    if (hit.hitbox < 0 || (exact && hit.hitbox != wanted) || budget <= 0)
        return false;
    --budget;
    return pathClear(ent, eye, eye + delta * hit.fraction);
}

static int hitboxPoints(CachedEntity *ent, int hb, const Vector &comp, Vector out[MAX_HITBOX_POINTS])
{
    auto *box = ent->hitboxes.GetHitbox(hb);
    if (!box || !box->bbox)
        return 0;
    const int bone = box->bbox->bone;
    if (bone < 0 || bone >= (int) ent->hitboxes.bones.size())
        return 0;
    const matrix3x4_t &matrix = ent->hitboxes.bones[bone];
    const Vector center       = (box->bbox->bbmin + box->bbox->bbmax) * 0.5f;
    int n                     = 0;
    VectorTransform(center, matrix, out[n]);
    out[n++] += comp;
    if (!*multipoint)
        return n;
    Vector half           = (box->bbox->bbmax - box->bbox->bbmin) * 0.5f * std::clamp(*multipoint_scale, MIN_POINT_SCALE, MAX_POINT_SCALE);
    const Vector min_half = (box->bbox->bbmax - box->bbox->bbmin) * 0.5f * MIN_POINT_SCALE;
    const float margin    = comp.Length();
    if (margin > 0.0f)
    {
        half.x = std::max(min_half.x, half.x - margin);
        half.y = std::max(min_half.y, half.y - margin);
        half.z = std::max(min_half.z, half.z - margin);
    }
    for (const auto &face : FACE_DIRECTIONS)
    {
        VectorTransform(center + Vector(face[0] * half.x, face[1] * half.y, face[2] * half.z), matrix, out[n]);
        out[n++] += comp;
    }
    for (int corner = 0; corner < 8; ++corner)
    {
        VectorTransform(center + Vector((corner & 1) ? half.x : -half.x, (corner & 2) ? half.y : -half.y, (corner & 4) ? half.z : -half.z), matrix, out[n]);
        out[n++] += comp;
    }
    return n;
}

static bool hitboxShot(CachedEntity *ent, int hb, bool exact, int &budget, const Vector &comp, Vector &out)
{
    Vector points[MAX_HITBOX_POINTS];
    const int n = hitboxPoints(ent, hb, comp, points);
    if (n <= 0)
        return false;
    const Vector eye    = g_pLocalPlayer->v_Eye;
    const Vector origin = eye - comp;

    auto *box                 = ent->hitboxes.GetHitbox(hb);
    const mstudiobbox_t *bbox = box ? box->bbox : nullptr;
    const matrix3x4_t *bone   = nullptr;
    if (bbox && bbox->bone >= 0 && bbox->bone < (int) ent->hitboxes.bones.size())
        bone = &ent->hitboxes.bones[bbox->bone];

    int order[MAX_HITBOX_POINTS];
    float depth[MAX_HITBOX_POINTS];
    int m = 0;
    for (int i = 0; i < n; ++i)
    {
        Vector direction = points[i] - eye;
        if (direction.NormalizeInPlace() < 1.0f)
            continue;
        float chord = 0.0f;
        if (bone && bbox)
        {
            float enter, exit;
            if (rayEntersBox(*bone, bbox, origin, direction * BULLET_RANGE, enter, exit))
                chord = (exit - enter) * BULLET_RANGE;
        }
        order[m] = i;
        depth[m] = chord;
        ++m;
    }
    for (int i = 1; i < m; ++i)
    {
        const int carry_idx   = order[i];
        const float carry_val = depth[i];
        int j                 = i - 1;
        while (j >= 0 && depth[j] < carry_val)
        {
            depth[j + 1] = depth[j];
            order[j + 1] = order[j];
            --j;
        }
        depth[j + 1] = carry_val;
        order[j + 1] = carry_idx;
    }

    for (int k = 0; k < m && budget > 0; ++k)
    {
        Vector direction = points[order[k]] - eye;
        if (direction.NormalizeInPlace() < 1.0f)
            continue;
        if (shotLands(ent, eye, direction, hb, exact, budget, comp))
        {
            out = points[order[k]];
            return true;
        }
    }
    return false;
}

static bool entityShotLands(CachedEntity *ent, const Vector &eye, const Vector &direction)
{
    trace_t tr{};
    Ray_t ray;
    ray.Init(eye, eye + direction * BULLET_RANGE);
    trace::filter_default.SetSelf(RAW_ENT(LOCAL_E));
    g_ITrace->TraceRay(ray, BULLET_MASK, &trace::filter_default, &tr);
    return (IClientEntity *) tr.m_pEnt == RAW_ENT(ent);
}

static bool bulletRayOnHitbox(const aim_target &target)
{
    if (!target.ent || CE_BAD(LOCAL_E))
        return false;
    Vector ang = current_user_cmd->viewangles;
    if (netvar.vecPunchAngle)
        ang += CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
    Vector forward;
    AngleVectors2(VectorToQAngle(ang), &forward);
    if (target.ent->m_Type() != ENTITY_PLAYER)
        return entityShotLands(target.ent, g_pLocalPlayer->v_Eye, forward);
    int budget       = 1;
    const bool exact = target.hitbox == hitbox_t::head && headshotMatters();
    return shotLands(target.ent, g_pLocalPlayer->v_Eye, forward, target.hitbox, exact, budget, target.compensation);
}

static bool hitscanResolve(aim_target &t)
{
    CachedEntity *ent = t.ent;
    if (!ent)
        return false;

    if (ent->m_Type() == ENTITY_PLAYER)
    {
        int order[HITBOXES_SIZE + 1];
        int count = 0;
        auto add  = [&](int hb)
        {
            if (hb < 0 || hb >= HITBOXES_SIZE || count >= HITBOXES_SIZE + 1)
                return;
            for (int i = 0; i < count; ++i)
                if (order[i] == hb)
                    return;
            order[count++] = hb;
        };
        add(t.hitbox);
        for (int hb : BODY_HITBOX_ORDER)
            add(hb);

        const int available = ent->hitboxes.GetNumHitboxes();
        const bool exact    = t.hitbox == hitbox_t::head && headshotMatters();
        int budget          = HITSCAN_TRACE_BUDGET;
        for (int i = 0; i < count && budget > 0; ++i)
        {
            const int hb = order[i];
            if (hb >= available)
                continue;
            Vector point;
            if (!hitboxShot(ent, hb, exact && hb == hitbox_t::head, budget, t.compensation, point))
                continue;
            t.hitbox       = hb;
            t.aim_position = point;
            t.visible      = true;
            t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, point);
            return true;
        }
        return false;
    }

    const Vector point = predictEntity(t);
    Vector direction   = point - g_pLocalPlayer->v_Eye;
    if (direction.NormalizeInPlace() < 1.0f || !entityShotLands(ent, g_pLocalPlayer->v_Eye, direction))
        return false;
    t.aim_position = point;
    t.visible      = true;
    return true;
}

#define GET_MIDDLE(c1, c2) (corners[c1] + corners[c2]) / 2.0f

static std::vector<Vector> hitpointsForBox(CachedEntity *ent, int hb)
{
    std::vector<Vector> hitpoints;
    auto box = ent->hitboxes.GetHitbox(hb);
    if (!box || !box->bbox)
        return hitpoints;
    if (box->bbox->bone < 0 || box->bbox->bone >= (int) ent->hitboxes.bones.size())
        return hitpoints;

    auto transform = ent->hitboxes.GetBones()[box->bbox->bone];
    QAngle rotation;
    Vector origin;
    MatrixAngles(transform, rotation, origin);

    Vector corners[8];
    GenerateBoxVertices(origin, rotation, box->bbox->bbmin, box->bbox->bbmax, corners);

    const float shrink_size = isHitboxMedium(hb) ? 6.0f : 3.0f;
    for (int i = 0; i < 8; ++i)
        corners[i] += (corners[7 - i] - corners[i]) / shrink_size;

    const Vector line_positions[12] = { GET_MIDDLE(0, 1), GET_MIDDLE(0, 2), GET_MIDDLE(1, 3), GET_MIDDLE(2, 3), GET_MIDDLE(7, 6), GET_MIDDLE(7, 5), GET_MIDDLE(6, 4), GET_MIDDLE(5, 4), GET_MIDDLE(0, 4), GET_MIDDLE(1, 5), GET_MIDDLE(2, 6), GET_MIDDLE(3, 7) };

    std::vector<Vector> positions;
    positions.reserve(20);
    positions.insert(positions.end(), corners, &corners[8]);
    positions.insert(positions.end(), line_positions, &line_positions[12]);

    for (int i = 0; i < 20; ++i)
    {
        trace_t trace;
        if (IsEntityVectorVisible(ent, positions[i], true, MASK_SHOT_HULL, &trace, true) && trace.hitbox == hb)
            hitpoints.push_back(positions[i]);
    }
    return hitpoints;
}

static std::vector<Vector> getValidHitpoints(CachedEntity *ent, int hb)
{
    std::vector<Vector> hitpoints;
    auto box = ent->hitboxes.GetHitbox(hb);
    if (!box || !box->bbox)
        return hitpoints;

    trace_t trace;
    if (IsEntityVectorVisible(ent, box->center, true, MASK_SHOT_HULL, &trace, true) && trace.hitbox == hb)
        hitpoints.push_back(box->center);

    auto body = hitpointsForBox(ent, hb);
    hitpoints.insert(hitpoints.end(), body.begin(), body.end());

    if (*vischeck_hitboxes)
    {
        if (*vischeck_hitboxes == 1 && playerlist::AccessData(ent).state != playerlist::k_EState::RAGE)
            return hitpoints;
        int i                 = 0;
        const uint8_t max_box = ent->hitboxes.GetNumHitboxes();
        while (hitpoints.empty() && i < max_box)
        {
            if (hb != i)
                hitpoints = hitpointsForBox(ent, i);
            ++i;
        }
    }
    return hitpoints;
}

static std::optional<Vector> getBestHitpoint(CachedEntity *ent, int hb)
{
    auto positions = getValidHitpoints(ent, hb);
    std::optional<Vector> best_pos = std::nullopt;
    float max_score                = FLT_MAX;
    for (auto const &position : positions)
    {
        float score = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, position);
        if (score < max_score)
        {
            best_pos  = position;
            max_score = score;
        }
    }
    return best_pos;
}

static bool validateTickFOV(tf2::backtrack::BacktrackData &tick)
{
    if (!fov)
        return true;
    for (auto &hb : tick.hitboxes)
        if (GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, hb.center) < fov + 2.0f)
            return true;
    return false;
}

static Vector staticAimPoint(CachedEntity *ent, int hb)
{
    switch (ent->m_Type())
    {
    case ENTITY_BUILDING:
        return GetBuildingPosition(ent);
    case ENTITY_NPC:
    {
        auto *box = ent->hitboxes.GetHitbox(std::max(0, ent->hitboxes.GetNumHitboxes() / 2 - 1));
        return box ? box->center : ent->m_vecOrigin();
    }
    default:
    {
        auto *box = ent->hitboxes.GetHitbox(hb);
        return box ? box->center : ent->m_vecOrigin();
    }
    }
}

Vector predictEntity(aim_target &target)
{
    Vector &result            = target.aim_position;
    const short int curr_type = target.ent->m_Type();

    switch (curr_type)
    {
    case ENTITY_PLAYER:
    {
        if (extrapolate)
            result = SimpleLatencyPrediction(target.ent, target.hitbox);
        else if (!*multipoint)
        {
            auto *box = target.ent->hitboxes.GetHitbox(target.hitbox);
            result    = box ? box->center : target.ent->m_vecOrigin();
        }
        else
        {
            std::optional<Vector> best_pos = getBestHitpoint(target.ent, target.hitbox);
            if (best_pos)
                result = *best_pos;
            else
            {
                auto *box = target.ent->hitboxes.GetHitbox(target.hitbox);
                result    = box ? box->center : target.ent->m_vecOrigin();
            }
        }
        break;
    }
    case ENTITY_BUILDING:
    case ENTITY_NPC:
        result = staticAimPoint(target.ent, target.hitbox);
        break;
    default:
        result = target.ent->m_vecOrigin();
        break;
    }
    result += target.compensation;
    target.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, result);
    target.aim_position = result;
    return result;
}

static void addAimPoint(std::vector<projsolve::AimPoint> &points, const Vector &offset, bool ground_only, float tolerance)
{
    for (auto const &existing : points)
        if (existing.offset.DistToSqr(offset) < 1.0f)
            return;
    projsolve::AimPoint ap;
    ap.offset      = offset;
    ap.ground_only = ground_only;
    ap.tolerance   = tolerance;
    points.push_back(ap);
}

static void buildProjectileAimPoints(CachedEntity *ent, int hb, std::vector<projsolve::AimPoint> &points)
{
    points.clear();
    const Vector origin  = re::C_BaseEntity::GetAbsOrigin(RAW_ENT(ent));
    const float body_tol = proj_model.hull + PROJ_POINT_MARGIN;
    const int count      = ent->hitboxes.GetNumHitboxes();

    auto push_box = [&](int box_id)
    {
        if (box_id < 0 || box_id >= count)
            return;
        auto *box = ent->hitboxes.GetHitbox(box_id);
        if (!box || !box->bbox)
            return;
        addAimPoint(points, box->center - origin, false, body_tol);
    };

    if (*proj_splash && CE_GOOD(LOCAL_W) && wantsSplash(LOCAL_W->m_iClassID()))
        addAimPoint(points, Vector(0.0f, 0.0f, 0.0f), true, proj_model.hull + PROJ_SPLASH_MARGIN);

    push_box(hb);
    push_box(hitbox_t::spine_1);
    if (*multipoint || *vischeck_hitboxes)
    {
        push_box(hitbox_t::spine_2);
        push_box(hitbox_t::pelvis);
        push_box(hitbox_t::head);
    }
    if (points.empty())
        addAimPoint(points, Vector(0.0f, 0.0f, 0.0f), false, body_tol);
}

static bool projectileResolve(aim_target &t, bool want_trail, projsolve::Solution *out_solution)
{
    CachedEntity *ent = t.ent;
    if (!ent || !proj_model.valid)
        return false;

    const float delay = projsolve::latencyDelay();
    projsolve::Solution sol;
    bool ok = false;

    if (ent->m_Type() == ENTITY_PLAYER && *proj_solver)
    {
        std::vector<projsolve::AimPoint> points;
        buildProjectileAimPoints(ent, t.hitbox, points);
        const bool grounded = isGrounded(ent);
        std::vector<projsolve::AimPoint> usable;
        usable.reserve(points.size());
        for (auto const &ap : points)
            if (!ap.ground_only || grounded)
                usable.push_back(ap);
        if (usable.empty())
            return false;
        ok = projsolve::solveMoving(proj_model, ent, usable, delay, *proj_max_time, *proj_strafe, want_trail, sol);
    }
    else
        ok = projsolve::solveStatic(proj_model, ent, staticAimPoint(ent, t.hitbox), entityVelocity(ent), delay, proj_model.hull + PROJ_POINT_MARGIN, want_trail, sol);

    if (!ok)
        return false;

    t.aim_position = sol.point;
    t.launch_view  = sol.launch.view;
    t.has_launch   = true;
    t.lead         = sol.lead;
    t.visible      = true;
    t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, sol.point);
    if (out_solution)
        *out_solution = std::move(sol);
    return true;
}

static bool waitForChargeBlocks(CachedEntity *entity)
{
    float cdmg  = CE_FLOAT(LOCAL_W, netvar.flChargedDamage) * 3.0f;
    float maxhs = 450.0f;
    if (CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 230 || HasCondition<TFCond_Jarated>(entity))
    {
        cdmg  = int(CE_FLOAT(LOCAL_W, netvar.flChargedDamage) * 1.35f);
        maxhs = 203.0f;
    }
    bool maxCharge = cdmg >= maxhs;
    if (IsPlayerInvisible(entity))
        cdmg = (cdmg * 0.80f) - 1.0f;
    else if (HasCondition<TFCond_UberBulletResist>(entity))
        cdmg = (cdmg * 0.25f) - 1.0f;
    else if (HasCondition<TFCond_SmallBulletResist>(entity))
        cdmg = (cdmg * 0.90f) - 1.0f;

    float hsdmg = 150.0f;
    if (CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 230)
        hsdmg = int(50.0f * 1.35f);

    int health = entity->m_iHealth();
    return !(health <= hsdmg || health <= cdmg || !g_pLocalPlayer->bZoomed || (maxCharge && health > maxhs));
}

static bool resolveHitboxVischeck(CachedEntity *entity, aim_target &t)
{
    if (!*vischeck_hitboxes || *multipoint || GetWeaponMode() == weapon_hitscan)
        return true;
    if (*vischeck_hitboxes == 1 && playerlist::AccessData(entity).state != playerlist::k_EState::RAGE)
        return true;
    if (projectile_required)
        return true;

    auto *preferred_box = entity->hitboxes.GetHitbox(t.hitbox);
    if (preferred_box && IsEntityVectorVisible(entity, preferred_box->center, true, MASK_SHOT_HULL, nullptr, true))
        return true;

    const int max_box = entity->hitboxes.GetNumHitboxes();
    int best_box      = -1;
    float best_fov    = FLT_MAX;
    for (int i = 0; i < max_box; ++i)
    {
        if (i == t.hitbox)
            continue;
        auto *box_i = entity->hitboxes.GetHitbox(i);
        if (!box_i)
            continue;
        if (!IsEntityVectorVisible(entity, box_i->center, true, MASK_SHOT_HULL, nullptr, true))
            continue;
        const float score = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, box_i->center);
        if (score < best_fov)
        {
            best_fov = score;
            best_box = i;
        }
    }
    if (best_box < 0)
        return false;
    t.hitbox = best_box;
    return true;
}

static bool passesTargetFilters(CachedEntity *entity)
{
    const int current_type = entity->m_Type();

    switch (current_type)
    {
    case ENTITY_PLAYER:
    {
        if (entity == LOCAL_E || !entity->m_bAlivePlayer())
            return false;
        if (!playerTeamCheck(entity) || !player_tools::shouldTarget(entity) || IsPlayerInvulnerable(entity))
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        if (rageonly && playerlist::AccessData(entity).state != playerlist::k_EState::RAGE)
            return false;
        if (wait_for_charge && g_pLocalPlayer->holding_sniper_rifle && waitForChargeBlocks(entity))
            return false;

        if (ignore_cloak || ignore_deadringer)
        {
            if (IsPlayerInvisible(entity))
            {
                if (HasWeapon(entity, 59))
                {
                    if (ignore_deadringer)
                        return false;
                }
                else if (ignore_cloak && !HasCondition<TFCond_OnFire>(entity) && !HasCondition<TFCond_CloakFlicker>(entity))
                    return false;
            }
        }
        if (ignore_vaccinator && IsPlayerResistantToCurrentWeapon(entity))
            return false;
        return true;
    }
    case ENTITY_BUILDING:
    {
        if (!(buildings_other || buildings_sentry) || !entity->m_bEnemy())
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        if (!(buildings_other && buildings_sentry))
        {
            if (entity->m_iClassID() == CL_CLASS(CObjectSentrygun))
            {
                if (!buildings_sentry)
                    return false;
            }
            else if (!buildings_other)
                return false;
        }
        return true;
    }
    case ENTITY_NPC:
    {
        if (!npcs || entity->m_iTeam() == LOCAL_E->m_iTeam())
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        return true;
    }
    default:
        break;
    }

    if (entity->m_iClassID() == CL_CLASS(CTFGrenadePipebombProjectile))
    {
        if (!stickybot || !(GetWeaponMode() == weapon_hitscan || GetWeaponMode() == weapon_melee))
            return false;
        if (entity->m_flDistance() > effectiveTargetingRange() || !entity->m_bEnemy())
            return false;
        if (CE_INT(entity, netvar.iPipeType) != 1)
            return false;
        Vector velocity;
        velocity::EstimateAbsVelocity(RAW_ENT(entity), velocity);
        if (!velocity.IsZero())
            return false;
        return true;
    }
    return false;
}

static float cheapFov(CachedEntity *entity, int hb)
{
    Vector point;
    if (entity->m_Type() == ENTITY_PLAYER)
    {
        auto *box = entity->hitboxes.GetHitbox(hb);
        point     = box ? box->center : entity->m_vecOrigin();
    }
    else
        point = staticAimPoint(entity, hb);
    return GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, point);
}

aim_target getTarget(CachedEntity *entity)
{
    PROF_SECTION(PT_aimbot_targetstatecheck);
    aim_target t;
    t.ent          = entity;
    t.compensation = aimCompensation(entity);

    if (!passesTargetFilters(entity))
        return t;

    if (entity->m_Type() == ENTITY_PLAYER)
    {
        t.hitbox = bestHitbox(entity);
        if (!resolveHitboxVischeck(entity, t))
            return t;
    }
    t.valid = true;

    if (projectile_required)
    {
        if (!projectileResolve(t, false, nullptr))
        {
            t.valid = false;
            return t;
        }
    }
    else if (GetWeaponMode() == weapon_hitscan)
    {
        if (!hitscanResolve(t))
        {
            t.valid = false;
            return t;
        }
    }
    else
    {
        const Vector point = predictEntity(t);
        if (!IsEntityVectorVisible(entity, point, true, MASK_SHOT_HULL, nullptr, true))
        {
            t.valid = false;
            return t;
        }
        t.visible = true;
    }

    if (fov > 0.0f && t.fov > fov)
        t.valid = false;
    return t;
}

static float scoreTarget(CachedEntity *ent, const aim_target &target)
{
    float scr = 0.0f;
    switch ((int) priority_mode)
    {
    case 0:
        scr = GetScoreForEntity(ent);
        break;
    case 1:
        scr = 360.0f - target.fov;
        break;
    case 2:
        scr = 4096.0f - target.aim_position.DistTo(g_pLocalPlayer->v_Eye);
        break;
    case 3:
        scr = 450.0f - ent->m_iHealth();
        break;
    case 4:
        scr = target.aim_position.DistTo(g_pLocalPlayer->v_Eye);
        break;
    case 5:
        scr = ent->m_iHealth() * 4.0f;
        break;
    default:
        break;
    }
    if (!ent->m_bEnemy() && ent->m_Type() == ENTITY_PLAYER && CE_GOOD(LOCAL_W) && LOCAL_W->m_iClassID() == CL_CLASS(CTFCrossbow))
        scr = ((ent->m_iMaxHealth() - ent->m_iHealth()) / (float) ent->m_iMaxHealth()) * (*priority_mode == 2 ? 16384.0f : 2000.0f);
    if (prefer_medics && ent->m_bEnemy() && ent->m_Type() == ENTITY_PLAYER && CE_INT(ent, netvar.iClass) == tf_medic)
        scr += 40.0f;
    return scr;
}

static bool backtrackBest(CachedEntity *ent, aim_target &out, std::optional<tf2::backtrack::BacktrackData> &chosen)
{
    auto good_ticks_tmp = tf2::backtrack::getGoodTicks(ent);
    if (!good_ticks_tmp)
        return false;

    auto good_ticks = *good_ticks_tmp;
    if (backtrack_last_tick_only)
    {
        good_ticks.clear();
        good_ticks.push_back(good_ticks_tmp->back());
    }

    bool found     = false;
    float best_fov = FLT_MAX;
    for (auto &bt_tick : good_ticks)
    {
        if (!validateTickFOV(bt_tick))
            continue;
        hacks::tf2::backtrack::MoveToTick(bt_tick);
        aim_target candidate = getTarget(ent);
        if (candidate.valid && candidate.fov < best_fov)
        {
            best_fov = candidate.fov;
            out      = candidate;
            chosen   = bt_tick;
            found    = true;
        }
        hacks::tf2::backtrack::RestoreEntity(ent->m_IDX);
    }
    return found;
}

static bool resolveCandidate(CachedEntity *ent, aim_target &out, std::optional<tf2::backtrack::BacktrackData> &tick)
{
    if (shouldBacktrack(ent))
        return backtrackBest(ent, out, tick);
    out = getTarget(ent);
    return out.valid;
}

aim_target retrieveBestTarget(bool aimkey_state)
{
    if (target_lock && target_last.valid && aimkey_state && CE_GOOD(target_last.ent))
    {
        aim_target locked;
        std::optional<tf2::backtrack::BacktrackData> tick = std::nullopt;
        if (resolveCandidate(target_last.ent, locked, tick))
        {
            if (tick)
                hacks::tf2::backtrack::MoveToTick(*tick);
            return locked;
        }
    }

    struct scan_entry
    {
        CachedEntity *ent;
        float cheap_score;
    };

    std::vector<scan_entry> scan;
    scan.reserve(entity_cache::valid_ents.size());
    const float fov_gate = fov > 0.0f ? fov + FOV_PREGATE_MARGIN : 0.0f;

    for (auto const &ent : entity_cache::valid_ents)
    {
        if (CE_BAD(ent) || !passesTargetFilters(ent))
            continue;
        const int hb         = ent->m_Type() == ENTITY_PLAYER ? bestHitbox(ent) : -1;
        const float cheap_fv = cheapFov(ent, hb);
        if (fov_gate > 0.0f && cheap_fv > fov_gate && !shouldBacktrack(ent))
            continue;
        aim_target probe;
        probe.ent          = ent;
        probe.hitbox       = hb;
        probe.fov          = cheap_fv;
        probe.aim_position = ent->m_Type() == ENTITY_PLAYER ? ent->m_vecOrigin() : staticAimPoint(ent, hb);
        scan.push_back({ ent, scoreTarget(ent, probe) });
    }

    std::stable_sort(scan.begin(), scan.end(), [](const scan_entry &a, const scan_entry &b) { return a.cheap_score > b.cheap_score; });

    int budget = projectile_required ? std::max(1, (int) *proj_budget) : SCAN_BUDGET_HITSCAN;

    float best_score = -FLT_MAX;
    aim_target best;
    std::optional<tf2::backtrack::BacktrackData> best_tick = std::nullopt;

    for (auto const &entry : scan)
    {
        if (budget <= 0)
            break;
        --budget;

        aim_target target;
        std::optional<tf2::backtrack::BacktrackData> temp_tick = std::nullopt;
        if (!resolveCandidate(entry.ent, target, temp_tick))
            continue;

        if (*priority_mode == 6)
        {
            if (temp_tick)
                hacks::tf2::backtrack::MoveToTick(*temp_tick);
            return target;
        }

        const float scr = scoreTarget(entry.ent, target);
        target.score    = scr;
        if (scr > best_score)
        {
            best_score = scr;
            best       = target;
            best_tick  = temp_tick;
        }
    }

    if (best.valid && best_tick)
        hacks::tf2::backtrack::MoveToTick(*best_tick);
    return best;
}

bool aim(aim_target target)
{
    if (*miss_chance > 0 && UniformRandomInt(0, 99) < *miss_chance)
        return true;

    Vector angles;
    if (target.has_launch)
    {
        angles = target.launch_view;
        if (netvar.vecPunchAngle && CE_GOOD(LOCAL_E))
            angles -= CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
        fClampAngle(angles);
    }
    else
        angles = GetAimAtAngles(g_pLocalPlayer->v_Eye, target.aim_position, LOCAL_E);

    if (slow_aim)
        doSlowAim(angles);

#if ENABLE_VISUALS
    if (target.ent->m_Type() == ENTITY_PLAYER)
        hacks::shared::esp::SetEntityColor(target.ent, colors::target);
#endif
    current_user_cmd->viewangles = angles;

    if (silent && !slow_aim)
        g_pLocalPlayer->bUseSilentAngles = true;
    if (!shouldBacktrack(target.ent))
        if (auto tick = lagcomp::tickFor(target.ent))
            lagcomp::stamp(*tick);
    aimed_this_tick = true;
    return true;
}

static bool begancharge = false;
static int begansticky  = 0;

void doAutoshoot(aim_target target)
{
    if (!autoshoot)
        return;
    if (IsPlayerDisguised(g_pLocalPlayer->entity) && !autoshoot_disguised)
        return;

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFCompoundBow) || g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFCannon))
    {
        if (!only_can_shoot && !begancharge)
        {
            current_user_cmd->buttons |= IN_ATTACK;
            begancharge = true;
            return;
        }
        begancharge = false;
        current_user_cmd->buttons &= ~IN_ATTACK;
        hacks::shared::antiaim::SetSafeSpace(5);
        return;
    }
    begancharge = false;

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFPipebombLauncher))
    {
        float chargebegin = CE_FLOAT(LOCAL_W, netvar.flChargeBeginTime);
        float chargetime  = g_GlobalVars->curtime - chargebegin;
        if ((chargetime >= 3.85f * *sticky_autoshoot) && begansticky > 3)
        {
            current_user_cmd->buttons &= ~IN_ATTACK;
            hacks::shared::antiaim::SetSafeSpace(5);
            begansticky = 0;
        }
        else
        {
            current_user_cmd->buttons |= IN_ATTACK;
            begansticky++;
        }
        return;
    }
    begansticky = 0;

    bool attack = true;
    if (g_pLocalPlayer->clazz == tf_class::tf_sniper)
    {
        if (g_pLocalPlayer->holding_sniper_rifle)
        {
            if (zoomed_only && !CanHeadshot())
                attack = false;
            if (wait_for_headshot && target.valid && target.ent->m_Type() == ENTITY_PLAYER && CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) != 230)
            {
                if (LOCAL_W->m_iClassID() == CL_CLASS(CTFSniperRifleClassic))
                {
                    if (!CanHeadshot())
                        attack = false;
                }
                else if (g_pLocalPlayer->bZoomed && !CanHeadshot())
                    attack = false;
            }
        }
    }
    else if (IsAmbassador(g_pLocalPlayer->weapon()))
    {
        if (!AmbassadorCanHeadshot() && (wait_for_charge || wait_for_headshot))
            attack = false;
    }
    else if (slow_aim && !slow_can_shoot)
        attack = false;
    else if (CE_INT(g_pLocalPlayer->weapon(), netvar.m_iClip1) == 0)
        attack = false;

    if (attack && g_pLocalPlayer->weapon_mode == weapon_hitscan && target.valid && !bulletRayOnHitbox(target))
        attack = false;

    if (attack)
    {
        current_user_cmd->buttons |= IN_ATTACK | (*autoreload && carryingHeatmaker() ? IN_RELOAD : 0);
        if (target.valid)
            hitrate::AimbotShot(target.ent->m_IDX, target.hitbox != head);
        *bSendPackets = true;
    }
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFLaserPointer))
        current_user_cmd->buttons |= IN_ATTACK2;
}

static bool projectileSpecialCases(aim_target target_entity, int weapon_case)
{
    if (weapon_case == CL_CLASS(CTFCompoundBow))
    {
        bool release = false;
        if (autoshoot)
            current_user_cmd->buttons |= IN_ATTACK;
        float begincharge = CE_FLOAT(g_pLocalPlayer->weapon(), netvar.flChargeBeginTime);
        float charge      = begincharge ? g_GlobalVars->curtime - begincharge : 0.0f;
        int damage        = std::floor(50.0f + 70.0f * fminf(1.0f, charge));
        int charge_damage = std::floor(50.0f + 70.0f * fminf(1.0f, charge)) * 3.0f;
        bool charge_ready = (*bow_autoshoot > 0.0f && charge >= *bow_autoshoot) || !wait_for_charge || charge >= 1.0f || damage >= target_entity.ent->m_iHealth() || charge_damage >= target_entity.ent->m_iHealth();
        if (HasCondition<TFCond_Slowed>(LOCAL_E) && (autoshoot || !(current_user_cmd->buttons & IN_ATTACK)) && charge_ready)
            release = true;
        return release;
    }
    if (weapon_case == CL_CLASS(CTFCannon))
    {
        bool release = false;
        if (autoshoot)
            current_user_cmd->buttons |= IN_ATTACK;
        float detonate_time = CE_FLOAT(LOCAL_W, netvar.flDetonateTime);
        if (detonate_time > g_GlobalVars->curtime)
        {
            if (wait_for_charge)
            {
                const float flight      = target_entity.lead > 0.0f ? target_entity.lead : target_entity.aim_position.DistTo(g_pLocalPlayer->v_Eye) / std::max(1.0f, cur_proj_speed);
                const float best_charge = flight + 0.1f;
                if (detonate_time - g_GlobalVars->curtime <= best_charge)
                    release = true;
            }
            else
                release = true;
        }
        return release;
    }
    if (weapon_case == CL_CLASS(CTFPipebombLauncher))
    {
        float chargebegin = CE_FLOAT(LOCAL_W, netvar.flChargeBeginTime);
        float chargetime  = g_GlobalVars->curtime - chargebegin;
        doAutoshoot();
        bool currently_charging_pipe = chargetime < 6.0f && chargetime && chargebegin;
        if (!(current_user_cmd->buttons & IN_ATTACK) && currently_charging_pipe)
        {
            aim(target_entity);
            return false;
        }
        return true;
    }
    return true;
}

static bool hitscanSpecialCases(aim_target target_entity, int weapon_case)
{
    if (weapon_case != CL_CLASS(CTFMinigun))
        return false;
    if (!minigun_tapfire)
    {
        doAutoshoot(target_entity);
        return true;
    }
    const int tapfire_ent_idx = target_entity.ent ? target_entity.ent->m_IDX : -1;
    static int tapfire_ent    = -2;
    if (tapfire_ent_idx != tapfire_ent)
    {
        tapfire_ent   = tapfire_ent_idx;
        tapfire_delay = 0;
    }
    tapfire_delay++;
    if (17 <= tapfire_delay || target_entity.ent->m_flDistance() <= 1250.0f)
    {
        doAutoshoot(target_entity);
        tapfire_delay = 0;
    }
    return true;
}

static void doAutoZoom(bool target_found)
{
    bool is_idle = target_found ? false : hacks::shared::followbot::isIdle();
    auto nearest = hacks::tf2::NavBot::getNearestPlayerDistance();
    static Timer zoom_time{};

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFMinigun) && (target_found || (*rev_distance && nearest.second <= *rev_distance)))
    {
        if (target_found)
            zoom_time.update();
        if (!g_pLocalPlayer->bRevved || !g_pLocalPlayer->bRevving)
            current_user_cmd->buttons |= IN_ATTACK2;
    }
    else if (auto_spin_up && g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFMinigun))
    {
        if (target_found)
            zoom_time.update();
        if (is_idle || !zoom_time.check(3000))
            current_user_cmd->buttons |= IN_ATTACK2;
        return;
    }

    if (auto_zoom && g_pLocalPlayer->holding_sniper_rifle && (target_found || is_idle || nearest.second < *zoom_distance))
    {
        if (target_found)
            zoom_time.update();
        if (!g_pLocalPlayer->bZoomed)
            current_user_cmd->buttons |= IN_ATTACK2;
    }
    else if (!target_found && nearest.second >= *zoom_distance)
    {
        if (auto_unzoom && g_pLocalPlayer->holding_sniper_rifle && g_pLocalPlayer->bZoomed && zoom_time.check(3000))
            current_user_cmd->buttons |= IN_ATTACK2;
    }
}

void doSlowAim(Vector &input_angle)
{
    auto viewangles = current_user_cmd->viewangles;
    if (netvar.vecPunchAngle)
        viewangles -= CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
    Vector slow_delta = { 0.0f, 0.0f, 0.0f };

    if (viewangles != input_angle)
    {
        slow_delta = input_angle - viewangles;
        while (slow_delta.y > 180.0f)
            slow_delta.y -= 360.0f;
        while (slow_delta.y < -180.0f)
            slow_delta.y += 360.0f;

        Vector step = slow_delta / slow_aim;
        input_angle = viewangles + step;
        slow_delta -= step;
        fClampAngle(input_angle);
    }
    slow_can_shoot = std::abs(slow_delta.y) < 0.17f && std::abs(slow_delta.x) < 0.17f;
}

static bool updateAimkey()
{
    static bool aimkey_flip       = false;
    static bool pressed_last_tick = false;
    static bool last_allow_aimkey = true;
    bool allow_aimkey             = true;

    if (aimkey && aimkey_mode)
    {
        bool key_down = aimkey.isKeyDown();
        switch ((int) aimkey_mode)
        {
        case 1:
            allow_aimkey = key_down;
            break;
        case 2:
            allow_aimkey = !key_down;
            break;
        case 3:
            if (!pressed_last_tick && key_down)
                aimkey_flip = !aimkey_flip;
            allow_aimkey = aimkey_flip;
            break;
        default:
            break;
        }
        hacks::shared::keybinds::Report("Aimbot", aimkey, hacks::shared::keybinds::FromKeyMode(*aimkey_mode), allow_aimkey);
        if (!autoshoot && CE_GOOD(LOCAL_W) && (LOCAL_W->m_iClassID() == CL_CLASS(CTFCompoundBow) || LOCAL_W->m_iClassID() == CL_CLASS(CTFCannon)))
        {
            if (!allow_aimkey && last_allow_aimkey)
            {
                allow_aimkey      = true;
                last_allow_aimkey = false;
            }
            else
                last_allow_aimkey = allow_aimkey;
        }
        else
            last_allow_aimkey = allow_aimkey;
        pressed_last_tick = key_down;
    }
    return allow_aimkey;
}

#if ENABLE_VISUALS
static bool mouseMoving()
{
    if ((g_GlobalVars->curtime - last_mouse_check) < 0.02f)
        SDL_GetMouseState(&prev_mouse_x, &prev_mouse_y);
    else
    {
        SDL_GetMouseState(&cur_mouse_x, &cur_mouse_y);
        last_mouse_check = g_GlobalVars->curtime;
    }
    if (prev_mouse_x != cur_mouse_x || prev_mouse_y != cur_mouse_y)
        stop_moving_time = g_GlobalVars->curtime + 0.5f;
    return g_GlobalVars->curtime <= stop_moving_time;
}
#endif

static bool shouldAim()
{
    if (current_user_cmd->buttons & IN_USE)
        return false;
    if (hacks::tf2::autorocketjump::isRunning())
        return false;
    if (g_pLocalPlayer->using_action_slot_item)
        return false;
    if (!g_pLocalPlayer->weapon() || g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFKnife) || CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 237 || CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 265)
        return false;
    if (CE_BYTE(g_pLocalPlayer->entity, netvar.m_bCarryingObject))
        return false;
    if (CE_BYTE(g_pLocalPlayer->entity, netvar.m_bFeignDeathReady))
        return false;
    if (g_pLocalPlayer->holding_sapper)
        return false;
    if (HasCondition<TFCond_Bonked>(g_pLocalPlayer->entity))
        return false;
    if (HasCondition<TFCond_Taunting>(g_pLocalPlayer->entity))
        return false;
    if (IsPlayerInvisible(g_pLocalPlayer->entity))
        return false;
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFMinigun) && CE_INT(LOCAL_E, netvar.m_iAmmo + 4) == 0)
        return false;
#if ENABLE_VISUALS
    if (assistance_only && !mouseMoving())
        return false;
#endif
    return true;
}

static void spectatorUpdate()
{
    switch (*specmode)
    {
    default:
    case 0:
        break;
    case 1:
        if (g_pLocalPlayer->spectator_state == g_pLocalPlayer->FIRSTPERSON)
        {
            enable   = *specenable;
            slow_aim = *specslow;
            fov      = *specfov;
        }
        break;
    case 2:
        if (g_pLocalPlayer->spectator_state != g_pLocalPlayer->NONE)
        {
            enable   = *specenable;
            slow_aim = *specslow;
            fov      = *specfov;
        }
        break;
    }
}

#if ENABLE_VISUALS
static void buildDrawState(const aim_target &target)
{
    draw_live = draw_state{};
    if (!*aimbot_debug || !target.valid || CE_BAD(target.ent))
        return;

    draw_live.has_target    = true;
    draw_live.aim_position  = target.aim_position;
    draw_live.target_origin = target.ent->m_vecOrigin();
    draw_live.target_color  = colors::EntityF(target.ent);
    draw_live.stamp         = g_GlobalVars->curtime;

    if (projectile_required && proj_model.valid)
    {
        aim_target copy = target;
        projsolve::Solution sol;
        if (projectileResolve(copy, true, &sol))
            draw_live.arc = std::move(sol.projectile_path);
    }
}

static void publishDrawState()
{
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_snapshot = draw_live;
}
#endif

static void createMoveInner()
{
    enable          = *normal_enable;
    slow_aim        = *normal_slow_aim;
    fov             = *normal_fov;
    aimed_this_tick = false;

    bool aimkey_status = updateAimkey();

    if (*specmode != 0)
        spectatorUpdate();

    if (!enable || !LOCAL_E->m_bAlivePlayer() || !g_pLocalPlayer->entity || !aimkey_status || !shouldAim())
    {
        target_last.valid = false;
        return;
    }
    if (*only_can_shoot && !slow_aim && !CanShoot())
    {
        target_last.valid = false;
        return;
    }

    doAutoZoom(false);
    if (hacks::tf2::antianticheat::enabled)
        fov = std::min(fov > 0.0f ? fov : FLT_MAX, 10.0f);

    bool should_bt      = hacks::tf2::backtrack::backtrackEnabled();
    int weapon_mode     = g_pLocalPlayer->weapon_mode;
    projectile_mode     = false;
    projectile_required = false;
    proj_model          = projsolve::Model{};

    switch (weapon_mode)
    {
    case weapon_hitscan:
    {
        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        if (target_last.valid)
        {
            aim(target_last);
            if (*auto_zoom)
                doAutoZoom(true);
            int weapon_case = LOCAL_W->m_iClassID();
            if (!hitscanSpecialCases(target_last, weapon_case))
                doAutoshoot(target_last);
        }
        break;
    }
    case weapon_melee:
    {
        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        if (target_last.valid)
        {
            aim(target_last);
            doAutoshoot(target_last);
        }
        break;
    }
    case weapon_projectile:
    case weapon_throwable:
    {
        if (!projectile_aimbot)
            break;
        projectile_required = true;
        projectile_mode     = GetProjectileData(g_pLocalPlayer->weapon(), cur_proj_speed, cur_proj_grav, cur_proj_start_vel);
        if (!projectile_mode || !projsolve::modelFor(g_pLocalPlayer->weapon(), proj_model))
        {
            projectile_required = false;
            target_last.valid   = false;
            return;
        }
        if (proj_speed)
            cur_proj_speed = *proj_speed;
        if (proj_gravity)
            cur_proj_grav = *proj_gravity;
        if (proj_start_vel)
            cur_proj_start_vel = *proj_start_vel;
        projsolve::applyOverrides(proj_model, *proj_speed, *proj_gravity, *proj_start_vel);

        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        if (target_last.valid)
        {
            int weapon_case = g_pLocalPlayer->weapon()->m_iClassID();
            if (projectileSpecialCases(target_last, weapon_case))
            {
                aim(target_last);
                doAutoshoot(target_last);
            }
        }
        break;
    }
    }
}

static void createMove()
{
    createMoveInner();
#if ENABLE_VISUALS
    buildDrawState(target_last);
    publishDrawState();
#endif
}

static void createMoveWarp()
{
    createMove();
}

bool isAiming()
{
    return aimed_this_tick;
}

CachedEntity *CurrentTarget()
{
    return target_last.valid ? target_last.ent : nullptr;
}

static void reset()
{
    target_last         = {};
    projectile_mode     = false;
    projectile_required = false;
    proj_model          = projsolve::Model{};
#if ENABLE_VISUALS
    draw_live = draw_state{};
    {
        std::lock_guard<std::mutex> lock(draw_mutex);
        draw_snapshot = draw_state{};
    }
#endif
}

#if ENABLE_VISUALS
static void drawAimDebug()
{
    draw_state snap;
    {
        std::lock_guard<std::mutex> lock(draw_mutex);
        snap = draw_snapshot;
    }
    if (!snap.has_target)
        return;
    if (g_GlobalVars && g_GlobalVars->curtime - snap.stamp > DRAW_STALE_TIME)
        return;

    Vector screen, oscreen;
    if (draw::WorldToScreen(snap.aim_position, screen))
    {
        draw::Rectangle(screen.x - 2, screen.y - 2, 4, 4, colors::white);
        if (draw::WorldToScreen(snap.target_origin, oscreen))
            draw::Line(oscreen.x, oscreen.y, screen.x - oscreen.x, screen.y - oscreen.y, snap.target_color, 0.5f);
    }

    Vector prev;
    bool have_prev = false;
    for (auto const &point : snap.arc)
    {
        Vector cur;
        if (!draw::WorldToScreen(point, cur))
        {
            have_prev = false;
            continue;
        }
        if (have_prev)
            draw::Line(prev.x, prev.y, cur.x - prev.x, cur.y - prev.y, colors::yellow, 0.5f);
        prev      = cur;
        have_prev = true;
    }
}

static void drawText()
{
    if (!enable)
        return;

    if (fov_draw && float(fov) > 0.0f && float(fov) < 180.0f)
    {
        if (CE_GOOD(LOCAL_E) && LOCAL_E->m_bAlivePlayer())
        {
            rgba_t color = colors::gui;
            color.a      = float(fovcircle_opacity);

            const int width  = draw::width;
            const int height = draw::height;
            if (width <= 0 || height <= 0)
                return;

            float mon_fov  = (float(width) / float(height) / (4.0f / 3.0f));
            float fov_real = RAD2DEG(2 * atanf(mon_fov * tanf(DEG2RAD(draw::fov / 2))));
            float radius   = tan(DEG2RAD(float(fov)) / 2) / tan(DEG2RAD(fov_real) / 2) * (width);

            draw::Circle(width / 2, height / 2, radius, color, 1, 100);
        }
    }

    if (!aimbot_debug)
        return;
    drawAimDebug();
}
#endif

static void rvarCallback(settings::VariableBase<float> &, float after)
{
    force_backtrack_aimbot = after >= 200.0f;
}

static InitRoutine EC(
    []()
    {
        hacks::tf2::backtrack::latency.installChangeCallback(rvarCallback);
        EC::Register(EC::LevelInit, reset, "INIT_Aimbot", EC::average);
        EC::Register(EC::LevelShutdown, reset, "RESET_Aimbot", EC::average);
        EC::Register(EC::CreateMove, createMove, "CM_Aimbot", EC::late);
        EC::Register(EC::CreateMoveWarp, createMoveWarp, "CMW_Aimbot", EC::late);
#if ENABLE_VISUALS
        EC::Register(EC::Draw, drawText, "DRAW_Aimbot", EC::average);
#endif
    });

} // namespace hacks::shared::aimbot
