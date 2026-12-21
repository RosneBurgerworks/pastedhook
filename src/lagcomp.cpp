#include "common.hpp"
#include "lagcomp.hpp"
#include "MiscTemporary.hpp"

#include <array>
#include <cmath>

namespace lagcomp
{
static std::array<int, PLAYER_ARRAY_SIZE> render_simtick{};
static int render_tick = -1;
static Timer render_seen{};
static bool render_ever = false;

constexpr unsigned RENDER_STALE_MS  = 250;
constexpr float SERVER_UNLAG_WINDOW = 0.2f;
constexpr int WINDOW_SAFETY_TICKS   = 2;

void onRenderStart()
{
    render_tick = g_GlobalVars->tickcount;
    render_seen.update();
    render_ever       = true;
    const int max_idx = std::min(g_IEngine->GetMaxClients(), PLAYER_ARRAY_SIZE - 1);
    for (int i = 1; i <= max_idx; ++i)
    {
        IClientEntity *ent  = g_IEntityList->GetClientEntity(i);
        const float simtime = ent && !EntIsDormant(ent) ? NET_VAR(ent, netvar.m_flSimulationTime, float) : 0.0f;
        render_simtick[i]   = (simtime > 0.0f && std::isfinite(simtime)) ? TIME_TO_TICKS(simtime) : -1;
    }
}

int lerpTicks()
{
    return std::max(0, TIME_TO_TICKS(ClientInterpAmount()));
}

static int windowTicks()
{
    return std::max(1, TIME_TO_TICKS(SERVER_UNLAG_WINDOW) - WINDOW_SAFETY_TICKS);
}

static bool renderFresh()
{
    return render_ever && !render_seen.check(RENDER_STALE_MS);
}

static int renderTick()
{
    return renderFresh() ? render_tick : -1;
}

int staleTicks()
{
    const int rendered = renderTick();
    if (rendered < 0 || !current_user_cmd)
        return 0;
    return std::min(current_user_cmd->tick_count - rendered, windowTicks());
}

int residualFor(int tick)
{
    if (!current_user_cmd)
        return 0;
    const int window  = windowTicks();
    const int base    = current_user_cmd->tick_count;
    const int clamped = std::clamp(tick, base - window, base + window);
    return clamped - tick;
}

std::optional<int> tickFor(CachedEntity *ent)
{
    if (!ent || !current_user_cmd || ent->m_Type() != ENTITY_PLAYER || ent->m_IDX <= 0 || ent->m_IDX >= PLAYER_ARRAY_SIZE)
        return std::nullopt;
    const bool rendered = renderFresh();
    int tick;
    if (nolerp)
    {
        if (rendered && render_simtick[ent->m_IDX] > 0)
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
        if (!rendered || render_tick < 0)
            return std::nullopt;
        tick = render_tick;
    }
    if (std::abs(tick - current_user_cmd->tick_count) > windowTicks())
        return std::nullopt;
    return tick;
}

bool stamp(int tick)
{
    if (!current_user_cmd)
        return false;
    current_user_cmd->tick_count = tick + residualFor(tick);
    return true;
}

void levelInit()
{
    render_simtick.fill(-1);
    render_tick = -1;
    render_ever = false;
}
} // namespace lagcomp
