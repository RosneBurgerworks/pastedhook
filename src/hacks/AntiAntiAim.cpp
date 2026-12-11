/*
 * Created on 29.07.18.
 */

#include "common.hpp"
#include "hacks/AntiAntiAim.hpp"
#include "sdk/dt_recv_redef.h"
#include <array>
#include <cmath>
#include <deque>
#include <unordered_map>

namespace hacks::shared::anti_anti_aim
{
static settings::Boolean enable{ "anti-anti-aim.enable", "false" };
static settings::Boolean resolve_pitch{ "anti-anti-aim.pitch", "true" };
static settings::Boolean learn_from_shots{ "anti-anti-aim.brute-on-miss", "true" };
static settings::Boolean use_sniper_dot{ "anti-anti-aim.sniper-dot", "true" };
static settings::Boolean debug{ "anti-anti-aim.debug.enable", "false" };

constexpr float BUCKET_EDGE         = 89.9f;
constexpr float EXTREME_PITCH       = 89.0f;
constexpr float RESULT_MARGIN_MS    = 150.0f;
constexpr float HIT_WEIGHT          = 2.708f;
constexpr float MISS_WEIGHT         = 1.335f;
constexpr float MEMORY              = 0.85f;
constexpr float DOT_FRESH_SECONDS   = 0.2f;
constexpr float DOT_MATCH_DEGREES   = 25.0f;
constexpr float DOT_EVIDENCE_PERIOD = 2.0f;

enum Candidate : int
{
    OPPOSITE,
    LEVEL,
    SHOWN,
    CANDIDATE_COUNT
};

static const char *candidateName(int c)
{
    return c == OPPOSITE ? "opposite" : c == LEVEL ? "level" : "shown";
}

struct Tally
{
    std::array<float, CANDIDATE_COUNT> hits{};
    std::array<float, CANDIDATE_COUNT> misses{};
};

struct PlayerState
{
    float raw_pitch = 0.0f;
    int sign        = 0;
    Tally tally[2];
    float dot_pitch         = 0.0f;
    float dot_time          = -1.0f;
    float last_dot_evidence = -1.0f;
};

struct PendingShot
{
    uint64_t key;
    int idx;
    int sign;
    int candidate;
    Timer fired;
    unsigned window_ms;
};

static std::unordered_map<uint64_t, PlayerState> players;
static Tally global_tally[2];
static std::deque<PendingShot> pending;
static bool was_enabled = false;

static RecvVarProxyFn *pitch_proxy_slot = nullptr;
static RecvVarProxyFn original_pitch_proxy{};

static inline int side(int sign)
{
    return sign > 0 ? 1 : 0;
}

static inline int bucketOf(float decoded)
{
    return decoded >= BUCKET_EDGE ? 1 : decoded <= -BUCKET_EDGE ? -1 : 0;
}

static float candidatePitch(int sign, int c)
{
    switch (c)
    {
    case OPPOSITE:
        return -float(sign) * EXTREME_PITCH;
    case LEVEL:
        return 0.0f;
    default:
        return float(sign) * EXTREME_PITCH;
    }
}

static int chooseCandidate(const PlayerState &ps, int sign)
{
    const Tally &own = ps.tally[side(sign)];
    const Tally &all = global_tally[side(sign)];
    std::array<float, CANDIDATE_COUNT> prior{};
    float prior_sum = 0.0f;
    for (int c = 0; c < CANDIDATE_COUNT; ++c)
        prior_sum += prior[c] = (all.hits[c] + 1.0f) / (all.hits[c] + all.misses[c] + 2.0f);
    int best         = OPPOSITE;
    float best_score = -1e30f;
    for (int c = 0; c < CANDIDATE_COUNT; ++c)
    {
        const float score = std::log(prior[c] / prior_sum) + HIT_WEIGHT * own.hits[c] - MISS_WEIGHT * own.misses[c];
        if (score > best_score + 1e-4f)
        {
            best_score = score;
            best       = c;
        }
    }
    return best;
}

static bool dotFresh(const PlayerState &ps)
{
    const float now = g_GlobalVars->curtime;
    return use_sniper_dot && ps.dot_time >= 0.0f && ps.dot_time <= now && now - ps.dot_time <= DOT_FRESH_SECONDS;
}

static float resolvedPitch(const PlayerState &ps)
{
    if (dotFresh(ps))
        return ps.dot_pitch;
    return candidatePitch(ps.sign, chooseCandidate(ps, ps.sign));
}

static uint64_t keyFor(CachedEntity *ent)
{
    if (!ent || !ent->player_info)
        return 0;
    if (ent->player_info->friendsID)
        return ent->player_info->friendsID;
    if (ent->player_info->userID > 0)
        return (uint64_t(1) << 32) | uint32_t(ent->player_info->userID);
    return 0;
}

static const char *nameOf(CachedEntity *ent)
{
    return ent && ent->player_info ? ent->player_info->name : "?";
}

static void forgetOld(PlayerState &ps, int sign)
{
    Tally &own = ps.tally[side(sign)];
    for (int c = 0; c < CANDIDATE_COUNT; ++c)
    {
        own.hits[c] *= MEMORY;
        own.misses[c] *= MEMORY;
    }
}

static void record(PlayerState &ps, int sign, int candidate, bool hit)
{
    if (hit)
    {
        ps.tally[side(sign)].hits[candidate] += 1.0f;
        global_tally[side(sign)].hits[candidate] += 1.0f;
    }
    else
    {
        ps.tally[side(sign)].misses[candidate] += 1.0f;
        global_tally[side(sign)].misses[candidate] += 1.0f;
    }
}

static void pitchProxy(const CRecvProxyData *data, void *entity, void *out)
{
    const float decoded = data->m_Value.m_Float;
    *(float *) out      = decoded;
    if (!enable || !resolve_pitch)
        return;
    CachedEntity *ent = ENTITY(EntIndex((IClientEntity *) entity));
    if (CE_INVALID(ent) || !ent->m_bEnemy())
        return;
    const uint64_t key = keyFor(ent);
    if (!key)
        return;
    PlayerState &ps = players[key];
    ps.raw_pitch    = decoded;
    ps.sign         = bucketOf(decoded);
    if (ps.sign)
        *(float *) out = resolvedPitch(ps);
}

static void applyAll()
{
    for (auto const &player : entity_cache::player_cache)
    {
        if (CE_BAD(player) || !player->m_bAlivePlayer() || !player->m_bEnemy())
            continue;
        const uint64_t key = keyFor(player);
        if (!key)
            continue;
        auto it = players.find(key);
        if (it == players.end() || !it->second.sign)
            continue;
        CE_VECTOR(player, netvar.m_angEyeAngles).x = resolvedPitch(it->second);
    }
}

static void restoreAll()
{
    for (auto const &player : entity_cache::player_cache)
    {
        if (CE_BAD(player))
            continue;
        const uint64_t key = keyFor(player);
        auto it            = key ? players.find(key) : players.end();
        if (it != players.end() && it->second.sign)
            CE_VECTOR(player, netvar.m_angEyeAngles).x = it->second.raw_pitch;
    }
}

static void updateSniperDots()
{
    if (!use_sniper_dot)
        return;
    std::array<CachedEntity *, PLAYER_ARRAY_SIZE> dot_of{};
    for (auto &dot : entity_cache::valid_ents)
    {
        if (dot->m_iClassID() != CL_CLASS(CSniperDot))
            continue;
        const int owner = HandleToIDX(CE_INT(dot, netvar.m_hOwnerEntity));
        if (owner > 0 && owner < PLAYER_ARRAY_SIZE)
            dot_of[owner] = dot;
    }
    const float now = g_GlobalVars->curtime;
    for (auto const &player : entity_cache::player_cache)
    {
        if (CE_BAD(player) || !player->m_bAlivePlayer() || !player->m_bEnemy() || player->m_IDX <= 0 || player->m_IDX >= PLAYER_ARRAY_SIZE)
            continue;
        CachedEntity *dot = dot_of[player->m_IDX];
        if (!dot)
            continue;
        const uint64_t key = keyFor(player);
        if (!key)
            continue;
        PlayerState &ps = players[key];
        Vector to_dot = dot->m_vecOrigin() - re::C_BasePlayer::GetEyePosition(RAW_ENT(player));
        Vector angles;
        VectorAngles(to_dot, angles);
        ps.dot_pitch = AngleNormalizeTF(angles.x);
        ps.dot_time  = now;

        if (!learn_from_shots || !ps.sign || (ps.last_dot_evidence >= 0.0f && ps.last_dot_evidence <= now && now - ps.last_dot_evidence < DOT_EVIDENCE_PERIOD))
            continue;
        int match       = -1;
        float match_gap = DOT_MATCH_DEGREES;
        for (int c = 0; c < CANDIDATE_COUNT; ++c)
        {
            const float gap = std::fabs(candidatePitch(ps.sign, c) - ps.dot_pitch);
            if (gap < match_gap)
            {
                match_gap = gap;
                match     = c;
            }
        }
        if (match < 0)
            continue;
        ps.last_dot_evidence = now;
        forgetOld(ps, ps.sign);
        for (int c = 0; c < CANDIDATE_COUNT; ++c)
            record(ps, ps.sign, c, c == match);
        if (debug)
            logging::Info("AAA: %s's dot shows pitch %.1f behind %+d: %s", nameOf(player), ps.dot_pitch, ps.sign * 90, candidateName(match));
    }
}

static void scoreShot(const PendingShot &shot, bool hit_head, const char *how)
{
    auto it = players.find(shot.key);
    if (it == players.end())
        return;
    forgetOld(it->second, shot.sign);
    record(it->second, shot.sign, shot.candidate, hit_head);
    if (debug)
        logging::Info("AAA: shot at #%d behind %+d with %s: %s, next %s", shot.idx, shot.sign * 90, candidateName(shot.candidate), how, candidateName(chooseCandidate(it->second, shot.sign)));
}

static void expireShots()
{
    while (!pending.empty() && pending.front().fired.check(pending.front().window_ms))
    {
        const PendingShot shot = pending.front();
        pending.pop_front();
        CachedEntity *ent = ENTITY(shot.idx);
        if (CE_BAD(ent) || !ent->m_bAlivePlayer() || keyFor(ent) != shot.key)
            continue;
        scoreShot(shot, false, "missed");
    }
}

void onShot(int target_idx, bool aimed_at_head)
{
    if (!enable || !resolve_pitch || !learn_from_shots || !aimed_at_head)
        return;
    if (CE_BAD(LOCAL_E) || CE_BAD(LOCAL_W) || !g_pLocalPlayer->bZoomed)
        return;
    const int weapon_class = LOCAL_W->m_iClassID();
    if (weapon_class != CL_CLASS(CTFSniperRifle) && weapon_class != CL_CLASS(CTFSniperRifleDecap))
        return;
    if (re::CTFPlayerShared::IsCritBoosted(re::CTFPlayerShared::GetPlayerShared(RAW_ENT(LOCAL_E))))
        return;
    CachedEntity *ent = ENTITY(target_idx);
    if (CE_BAD(ent) || !ent->m_bAlivePlayer() || !ent->m_bEnemy())
        return;
    const uint64_t key = keyFor(ent);
    auto it            = key ? players.find(key) : players.end();
    if (it == players.end() || !it->second.sign || dotFresh(it->second))
        return;

    unsigned window = 200u + unsigned(RESULT_MARGIN_MS);
    if (auto *channel = g_IEngine->GetNetChannelInfo())
        window = unsigned((channel->GetLatency(FLOW_OUTGOING) + channel->GetLatency(FLOW_INCOMING)) * 1000.0f + RESULT_MARGIN_MS);
    PendingShot shot{ key, target_idx, it->second.sign, chooseCandidate(it->second, it->second.sign), Timer{}, window };
    shot.fired.update();
    pending.push_back(shot);
    while (pending.size() > 16)
        pending.pop_front();
}

void onHurt(int victim_idx, bool crit)
{
    for (auto it = pending.begin(); it != pending.end(); ++it)
    {
        if (it->idx != victim_idx)
            continue;
        const PendingShot shot = *it;
        pending.erase(it);
        scoreShot(shot, crit, crit ? "headshot" : "body hit");
        return;
    }
}

static void CreateMove()
{
    if (!enable)
        return;
    updateSniperDots();
    expireShots();
}

void frameStageNotify(ClientFrameStage_t stage)
{
    if (stage != FRAME_NET_UPDATE_POSTDATAUPDATE_START || !g_IEngine->IsInGame())
        return;
    if (!enable || !resolve_pitch)
    {
        if (was_enabled)
            restoreAll();
        was_enabled = false;
        return;
    }
    was_enabled = true;
    applyAll();
}

#if ENABLE_TEXTMODE
static void TextmodeApply()
{
    frameStageNotify(FRAME_NET_UPDATE_POSTDATAUPDATE_START);
}
#endif

void levelInit()
{
    players.clear();
    pending.clear();
}

static void hookPitchProxy()
{
    for (auto *client_class = g_IBaseClient->GetAllClasses(); client_class; client_class = client_class->m_pNext)
    {
        if (strcmp(client_class->m_pRecvTable->m_pNetTableName, "DT_TFPlayer"))
            continue;
        for (int i = 0; i < client_class->m_pRecvTable->m_nProps; ++i)
        {
            auto *prop = (RecvPropRedef *) &client_class->m_pRecvTable->m_pProps[i];
            if (strcmp(prop->m_pVarName, "tfnonlocaldata") || !prop->m_pDataTable)
                continue;
            for (int j = 0; j < prop->m_pDataTable->m_nProps; ++j)
            {
                auto *inner = (RecvPropRedef *) &prop->m_pDataTable->m_pProps[j];
                if (strcmp(inner->m_pVarName, "m_angEyeAngles[0]"))
                    continue;
                pitch_proxy_slot     = &inner->m_ProxyFn;
                original_pitch_proxy = inner->m_ProxyFn;
                inner->m_ProxyFn     = pitchProxy;
                return;
            }
        }
    }
    logging::Info("AAA: DT_TFPlayer.tfnonlocaldata.m_angEyeAngles[0] not found, resolver inactive");
}

static CatCommand status("resolver_status", "Print what the resolver has learnt",
                         []()
                         {
                             for (int s = 0; s < 2; ++s)
                             {
                                 const Tally &t = global_tally[s];
                                 logging::Info("AAA: all players behind %+d: opposite %.0f/%.0f, level %.0f/%.0f, shown %.0f/%.0f (hits/misses)", s ? 90 : -90, t.hits[0], t.misses[0], t.hits[1], t.misses[1], t.hits[2], t.misses[2]);
                             }
                             for (auto const &player : entity_cache::player_cache)
                             {
                                 if (CE_BAD(player) || !player->m_bEnemy())
                                     continue;
                                 const uint64_t key = keyFor(player);
                                 auto it            = key ? players.find(key) : players.end();
                                 if (it == players.end())
                                     continue;
                                 const PlayerState &ps = it->second;
                                 if (!ps.sign)
                                     continue;
                                 logging::Info("AAA: #%d %s shows %+.0f, using %s (%.1f)", player->m_IDX, nameOf(player), ps.raw_pitch, dotFresh(ps) ? "sniper dot" : candidateName(chooseCandidate(ps, ps.sign)), resolvedPitch(ps));
                             }
                         });

static InitRoutine init(
    []()
    {
        hookPitchProxy();
        EC::Register(EC::CreateMove, CreateMove, "cm_antiantiaim");
        EC::Register(EC::CreateMoveWarp, CreateMove, "cmw_antiantiaim");
#if ENABLE_TEXTMODE
        EC::Register(EC::CreateMove, TextmodeApply, "cm_textmodeantiantiaim");
        EC::Register(EC::CreateMoveWarp, TextmodeApply, "cmw_textmodeantiantiaim");
#endif
        EC::Register(
            EC::Shutdown,
            []()
            {
                if (pitch_proxy_slot)
                    *pitch_proxy_slot = original_pitch_proxy;
                if (g_IEngine && g_IEngine->IsInGame())
                    restoreAll();
            },
            "antiantiaim_shutdown");
    });
}
