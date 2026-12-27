#include "common.hpp"
#include "lagcomp.hpp"
#include "MiscTemporary.hpp"
#include "hacks/Backtrack.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace lagcomp
{
namespace
{
constexpr float UNLAG_WINDOW       = 0.2f;
constexpr float MAX_UNLAG          = 1.0f;
constexpr float TELEPORT_DIST_SQR  = 64.0f * 64.0f;
constexpr int WINDOW_SAFETY_TICKS  = 2;
constexpr unsigned RENDER_STALE_MS = 250;
constexpr int TRACK_SIZE           = 160;

struct Record
{
    int simtick;
    float x;
    float y;
    bool alive;
};

struct Track
{
    std::array<Record, TRACK_SIZE> records{};
    int head  = 0;
    int count = 0;

    void clear()
    {
        head  = 0;
        count = 0;
    }
    const Record &at(int age) const
    {
        return records[(head - age + TRACK_SIZE) % TRACK_SIZE];
    }
    void push(const Record &record)
    {
        head          = (head + 1) % TRACK_SIZE;
        records[head] = record;
        count         = std::min(count + 1, TRACK_SIZE);
    }
};

struct Window
{
    int lo;
    int hi;
};

enum class Walk
{
    Found,
    Empty,
    Dead,
    Teleport,
    Older
};

struct Counters
{
    unsigned long queries;
    unsigned long returned;
    unsigned long window;
    unsigned long history;
    unsigned long empty;
    unsigned long dead;
    unsigned long teleport;
    unsigned long older;
    unsigned long stamps;
    unsigned long clamped;
};

Counters counters{};
std::array<Track, PLAYER_ARRAY_SIZE> tracks{};
std::array<int, PLAYER_ARRAY_SIZE> render_simtick{};
int render_tick  = -1;
Timer render_seen{};
bool render_ever = false;
int base_command = -1;
int base_tick    = 0;

ConVar *Cvar(ConVar *&cache, const char *name)
{
    if (!cache && g_ICvar)
        cache = g_ICvar->FindVar(name);
    return cache;
}

bool renderFresh()
{
    return render_ever && !render_seen.check(RENDER_STALE_MS);
}

int baseTick()
{
    if (current_user_cmd->command_number != base_command)
    {
        base_command = current_user_cmd->command_number;
        base_tick    = current_user_cmd->tick_count;
    }
    return base_tick;
}

int halfWindowTicks()
{
    return std::max(1, TIME_TO_TICKS(UNLAG_WINDOW) - WINDOW_SAFETY_TICKS);
}

float roundTripLatency()
{
    auto *channel = g_IEngine ? g_IEngine->GetNetChannelInfo() : nullptr;
    if (!channel)
        return 0.0f;
    const float latency = channel->GetLatency(FLOW_OUTGOING);
    return std::isfinite(latency) ? std::max(0.0f, latency) : 0.0f;
}

float fakeLatency()
{
    const float fake = hacks::tf2::backtrack::getLatency() / 1000.0f;
    return std::isfinite(fake) ? std::max(0.0f, fake) : 0.0f;
}

int targetOf(int tick)
{
    return nolerp ? tick : tick - lerpTicks();
}

Window acceptedTargets()
{
    const float interval = TICK_INTERVAL;
    const float rtt      = roundTripLatency();
    const float correct  = std::clamp(rtt + fakeLatency() + TICKS_TO_TIME(lerpTicks()), 0.0f, MAX_UNLAG) - rtt;
    const float window   = UNLAG_WINDOW - TICKS_TO_TIME(WINDOW_SAFETY_TICKS);
    const int base       = baseTick();
    return { base - int(std::floor((correct + window) / interval)), base - int(std::ceil((correct - window) / interval)) };
}

bool serverKeeps(int target)
{
    const float server_time = TICKS_TO_TIME(baseTick()) + roundTripLatency();
    const float dead_time   = float(int(server_time - MAX_UNLAG));
    return TICKS_TO_TIME(target) >= dead_time;
}

bool lagCompensationOn()
{
    static ConVar *lag_compensation = nullptr;
    static ConVar *predict          = nullptr;
    ConVar *lc                      = Cvar(lag_compensation, "cl_lagcompensation");
    ConVar *pr                      = Cvar(predict, "cl_predict");
    return (!lc || lc->GetInt() != 0) && (!pr || pr->GetInt() != 0);
}

Walk walkTo(const Track &track, int target)
{
    if (track.count == 0)
        return Walk::Empty;
    float prev_x = track.at(0).x;
    float prev_y = track.at(0).y;
    for (int age = 0; age < track.count; ++age)
    {
        const Record &record = track.at(age);
        if (!record.alive)
            return Walk::Dead;
        const float dx = record.x - prev_x;
        const float dy = record.y - prev_y;
        if (dx * dx + dy * dy > TELEPORT_DIST_SQR)
            return Walk::Teleport;
        if (record.simtick <= target)
            return Walk::Found;
        prev_x = record.x;
        prev_y = record.y;
    }
    return Walk::Older;
}

void logCounters()
{
    int mirrored = 0;
    int deepest  = 0;
    for (const auto &track : tracks)
    {
        if (track.count)
            ++mirrored;
        deepest = std::max(deepest, track.count);
    }
    logging::Info("lagcomp: %lu aim queries, %lu got a tick; rejected: window %lu, history %lu, no records %lu, dead %lu, teleport %lu, older than mirror %lu", counters.queries, counters.returned, counters.window, counters.history, counters.empty, counters.dead, counters.teleport, counters.older);
    logging::Info("lagcomp: %lu stamps, %lu clamped into the window; lerp %d ticks, fake ping %.0f ms, %d players mirrored, deepest track %d records", counters.stamps, counters.clamped, lerpTicks(), fakeLatency() * 1000.0f, mirrored, deepest);
}

CatCommand lagcomp_stats("lagcomp_stats", "Log the lag compensation model counters", []() { logCounters(); });
} // namespace

void onRenderStart()
{
    render_tick = g_GlobalVars->tickcount;
    render_seen.update();
    render_ever       = true;
    const int max_idx = std::min(g_IEngine->GetMaxClients(), PLAYER_ARRAY_SIZE - 1);
    for (int i = 1; i <= max_idx; ++i)
    {
        IClientEntity *ent  = g_IEntityList->GetClientEntity(i);
        const float simtime = ent && !EntIsDormant(ent) ? NET_FLOAT(ent, netvar.m_flSimulationTime) : 0.0f;
        render_simtick[i]   = (simtime > 0.0f && std::isfinite(simtime)) ? TIME_TO_TICKS(simtime) : -1;
    }
}

void onNetUpdateEnd()
{
    if (!g_IEngine || !g_IEntityList)
        return;
    const int max_idx = std::min(g_IEngine->GetMaxClients(), PLAYER_ARRAY_SIZE - 1);
    for (int i = 1; i <= max_idx; ++i)
    {
        Track &track       = tracks[i];
        IClientEntity *ent = g_IEntityList->GetClientEntity(i);
        if (!ent || EntIsDormant(ent))
        {
            track.clear();
            continue;
        }
        const float simtime = NET_FLOAT(ent, netvar.m_flSimulationTime);
        if (!(simtime > 0.0f) || !std::isfinite(simtime))
        {
            track.clear();
            continue;
        }
        const int simtick = TIME_TO_TICKS(simtime);
        if (track.count)
        {
            if (simtick == track.at(0).simtick)
                continue;
            if (simtick < track.at(0).simtick)
                track.clear();
        }
        const Vector &origin = NET_VECTOR(ent, netvar.m_vecOrigin);
        track.push({ simtick, origin.x, origin.y, NET_BYTE(ent, netvar.iLifeState) == 0 });
    }
}

void levelInit()
{
    for (auto &track : tracks)
        track.clear();
    render_simtick.fill(-1);
    render_tick  = -1;
    render_ever  = false;
    base_command = -1;
}

float serverLerp()
{
    static ConVar *updaterate = nullptr;
    static ConVar *min_rate   = nullptr;
    static ConVar *max_rate   = nullptr;
    static ConVar *min_ratio  = nullptr;
    static ConVar *max_ratio  = nullptr;
    if (!cl_interpolate || !cl_interp || !cl_interp_ratio || !Cvar(updaterate, "cl_updaterate"))
        return 0.0f;
    if (cl_interpolate->GetInt() == 0)
        return 0.0f;
    int rate = updaterate->GetInt();
    if (Cvar(min_rate, "sv_minupdaterate") && Cvar(max_rate, "sv_maxupdaterate"))
    {
        const int lo = int(min_rate->GetFloat());
        const int hi = int(max_rate->GetFloat());
        if (hi >= lo)
            rate = std::clamp(rate, lo, hi);
    }
    float ratio = cl_interp_ratio->GetFloat();
    if (ratio == 0.0f)
        ratio = 1.0f;
    if (Cvar(min_ratio, "sv_client_min_interp_ratio") && Cvar(max_ratio, "sv_client_max_interp_ratio") && min_ratio->GetFloat() != -1.0f)
        ratio = std::min(std::max(ratio, min_ratio->GetFloat()), max_ratio->GetFloat());
    return std::max(cl_interp->GetFloat(), ratio / float(std::max(rate, 1)));
}

int lerpTicks()
{
    return std::max(0, TIME_TO_TICKS(serverLerp()));
}

int staleTicks()
{
    if (!renderFresh() || render_tick < 0 || !current_user_cmd)
        return 0;
    return std::min(baseTick() - render_tick, halfWindowTicks());
}

int residualFor(int tick)
{
    if (!current_user_cmd)
        return 0;
    const Window window = acceptedTargets();
    if (window.lo > window.hi)
        return 0;
    const int target = targetOf(tick);
    return std::clamp(target, window.lo, window.hi) - target;
}

bool rewindable(CachedEntity *ent, int tick)
{
    if (!ent || !current_user_cmd || CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || ent->m_IDX <= 0 || ent->m_IDX >= PLAYER_ARRAY_SIZE)
        return false;
    if (!lagCompensationOn())
        return false;
    const int target    = targetOf(tick);
    const Window window = acceptedTargets();
    if (target < window.lo || target > window.hi)
    {
        ++counters.window;
        return false;
    }
    if (!serverKeeps(target))
    {
        ++counters.history;
        return false;
    }
    switch (walkTo(tracks[ent->m_IDX], target))
    {
    case Walk::Found:
        return true;
    case Walk::Empty:
        ++counters.empty;
        break;
    case Walk::Dead:
        ++counters.dead;
        break;
    case Walk::Teleport:
        ++counters.teleport;
        break;
    case Walk::Older:
        ++counters.older;
        break;
    }
    return false;
}

std::optional<int> tickFor(CachedEntity *ent)
{
    if (!ent || !current_user_cmd || CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || ent->m_IDX <= 0 || ent->m_IDX >= PLAYER_ARRAY_SIZE)
        return std::nullopt;
    int tick;
    if (nolerp)
    {
        if (renderFresh() && render_simtick[ent->m_IDX] > 0)
            tick = render_simtick[ent->m_IDX];
        else
        {
            const float simtime = CE_FLOAT(ent, netvar.m_flSimulationTime);
            if (!(simtime > 0.0f) || !std::isfinite(simtime))
                return std::nullopt;
            tick = TIME_TO_TICKS(simtime);
        }
    }
    else
    {
        if (!renderFresh() || render_tick < 0)
            return std::nullopt;
        tick = render_tick;
    }
    ++counters.queries;
    if (!rewindable(ent, tick))
        return std::nullopt;
    ++counters.returned;
    return tick;
}

bool stamp(int tick)
{
    if (!current_user_cmd)
        return false;
    const int residual           = residualFor(tick);
    current_user_cmd->tick_count = tick + residual;
    ++counters.stamps;
    if (residual)
        ++counters.clamped;
    return true;
}
} // namespace lagcomp
