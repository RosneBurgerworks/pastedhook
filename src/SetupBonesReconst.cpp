#include "common.hpp"
#include "MiscTemporary.hpp"
#include "bone_setup.h"
#include "animationlayer.h"
#include "sdk/client_entity.hpp"

#include <cmath>
#include <memory>
#include <vector>

static_assert(sizeof(C_AnimationLayer) == 0x2C, "TF2 linux64 C_AnimationLayer is 0x2C");

namespace setupbones_reconst
{
constexpr int MAX_OVERLAYS        = 15;
constexpr int OVERLAY_SIZE_OFFSET = 16;
constexpr size_t MAX_CACHED_HDRS  = 64;

struct studio_entry
{
    const studiohdr_t *raw = nullptr;
    std::unique_ptr<CStudioHdr> hdr;
};

static std::vector<studio_entry> studio_cache;

static CStudioHdr *studioFor(const studiohdr_t *raw)
{
    for (const studio_entry &entry : studio_cache)
        if (entry.raw == raw)
            return entry.hdr.get();
    if (studio_cache.size() >= MAX_CACHED_HDRS)
        studio_cache.clear();
    auto hdr = std::make_unique<CStudioHdr>(raw, g_IMDLCache);
    if (!hdr->IsValid())
        return nullptr;
    studio_cache.push_back({ raw, std::move(hdr) });
    return studio_cache.back().hdr.get();
}

static void clearStudioCache()
{
    studio_cache.clear();
}

static Vector playerOrigin(IClientEntity *ent)
{
    const Vector abs = re::C_BaseEntity::GetAbsOrigin(ent);
    const Vector net = netvar.m_vecOrigin ? NET_VECTOR(ent, netvar.m_vecOrigin) : Vector{};
    if (!nolerp && !abs.IsZero())
        return abs;
    return net.IsZero() ? abs : net;
}

static QAngle playerAngles(IClientEntity *ent)
{
    using fn_t = const QAngle &(*)(IClientEntity *);
    return vfunc<fn_t>(ent, vtables::entity::get_render_angles, 0)(ent);
}

static const float *poseParameters(IClientEntity *ent)
{
    static float zero[MAXSTUDIOPOSEPARAM]{};
    return netvar.m_flPoseParameter ? &NET_FLOAT(ent, netvar.m_flPoseParameter) : zero;
}

static float finiteOr(float value, float fallback)
{
    return std::isfinite(value) ? value : fallback;
}

static void accumulateLayers(IClientEntity *ent, CStudioHdr *hdr, IBoneSetup &bone_setup, Vector pos[], Quaternion q[], float time)
{
    if (!netvar.m_AnimOverlay)
        return;
    const auto *layers = *reinterpret_cast<C_AnimationLayer *const *>(uintptr_t(ent) + netvar.m_AnimOverlay);
    const int count    = *reinterpret_cast<const int *>(uintptr_t(ent) + netvar.m_AnimOverlay + OVERLAY_SIZE_OFFSET);
    if (!layers || count <= 0 || count > MAX_OVERLAYS)
        return;

    int by_order[MAX_OVERLAYS];
    for (int &slot : by_order)
        slot = -1;
    for (int i = 0; i < count; ++i)
    {
        const C_AnimationLayer &layer = layers[i];
        const float weight            = layer.m_flWeight;
        const int order               = layer.m_nOrder;
        if (!std::isfinite(weight) || weight <= 0.0f || order < 0 || order >= count)
            continue;
        by_order[order] = i;
    }
    for (int order = 0; order < count; ++order)
    {
        if (by_order[order] < 0)
            continue;
        const C_AnimationLayer &layer = layers[by_order[order]];
        const int sequence            = layer.m_nSequence;
        if (sequence < 0 || sequence >= hdr->GetNumSeq())
            continue;
        bone_setup.AccumulatePose(pos, q, sequence, finiteOr(layer.m_flCycle, 0.0f), layer.m_flWeight, time, nullptr);
    }
}

float MainCycle(IClientEntity *ent)
{
    return ent ? finiteOr(NET_FLOAT(ent, netvar.m_flCycle), 0.0f) : 0.0f;
}

static void buildSkeleton(IClientEntity *ent, CStudioHdr *hdr, Vector pos[], Quaternion q[], int bone_mask, float time, float cycle)
{
    if (!hdr)
        return;
    IBoneSetup bone_setup(hdr, bone_mask, poseParameters(ent));
    bone_setup.InitPose(pos, q);
    if (!hdr->SequencesAvailable())
        return;

    const int sequence = NET_INT(ent, netvar.m_nSequence);
    if (sequence >= 0 && sequence < hdr->GetNumSeq())
        bone_setup.AccumulatePose(pos, q, sequence, cycle, 1.0f, time, nullptr);

    accumulateLayers(ent, hdr, bone_setup, pos, q, time);
    bone_setup.CalcAutoplaySequences(pos, q, time, nullptr);
    if (netvar.m_flEncodedController)
        bone_setup.CalcBoneAdj(pos, q, &NET_FLOAT(ent, netvar.m_flEncodedController));
}

void GetSkeleton(IClientEntity *ent, CStudioHdr *hdr, Vector pos[], Quaternion q[], int bone_mask, float time)
{
    buildSkeleton(ent, hdr, pos, q, bone_mask, time, MainCycle(ent));
}

static bool buildBones(IClientEntity *ent, matrix3x4_t *bone_to_world, int bone_mask, float time, const float *cycle)
{
    if (!ent || !bone_to_world || !g_IModelInfo || !g_IMDLCache)
        return false;
    const model_t *model = EntGetModel(ent);
    if (!model)
        return false;
    const studiohdr_t *raw = g_IModelInfo->GetStudiomodel(model);
    if (!raw)
        return false;
    CStudioHdr *hdr = studioFor(raw);
    if (!hdr)
        return false;

    Vector pos[MAXSTUDIOBONES];
    Quaternion q[MAXSTUDIOBONES];
    const float main_cycle = cycle && std::isfinite(*cycle) ? *cycle : MainCycle(ent);
    buildSkeleton(ent, hdr, pos, q, bone_mask, finiteOr(time, g_GlobalVars->curtime), main_cycle);

    float scale = netvar.m_flModelScale ? NET_FLOAT(ent, netvar.m_flModelScale) : 1.0f;
    if (!std::isfinite(scale) || scale <= 0.0f)
        scale = 1.0f;
    Studio_BuildMatrices(hdr, playerAngles(ent), playerOrigin(ent), pos, q, -1, scale, bone_to_world, bone_mask);
    return true;
}

bool SetupBones(IClientEntity *ent, matrix3x4_t *bone_to_world, int bone_mask, float time)
{
    return buildBones(ent, bone_to_world, bone_mask, time, nullptr);
}

bool SetupBonesAtCycle(IClientEntity *ent, matrix3x4_t *bone_to_world, int bone_mask, float time, float cycle)
{
    return buildBones(ent, bone_to_world, bone_mask, time, &cycle);
}

Vector BuildOrigin(IClientEntity *ent)
{
    return ent ? playerOrigin(ent) : Vector{};
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::LevelInit, clearStudioCache, "setupbones_reconst_levelinit");
        EC::Register(EC::LevelShutdown, clearStudioCache, "setupbones_reconst_levelshutdown");
        EC::Register(EC::Shutdown, clearStudioCache, "setupbones_reconst_shutdown");
    });
} // namespace setupbones_reconst
