#include "common.hpp"
#include "lagcomp.hpp"
#include "MiscTemporary.hpp"

#include <array>

namespace lagcomp
{
static std::array<float, PLAYER_ARRAY_SIZE> render_simtime{};
static float render_curtime = 0.0f;
static Timer render_seen{};
static bool render_ever = false;

constexpr unsigned RENDER_STALE_MS = 250;

void onRenderStart()
{
    render_curtime = g_GlobalVars->curtime;
    render_seen.update();
    render_ever        = true;
    const int max_idx  = std::min(g_IEngine->GetMaxClients(), PLAYER_ARRAY_SIZE - 1);
    for (int i = 1; i <= max_idx; ++i)
    {
        IClientEntity *ent = g_IEntityList->GetClientEntity(i);
        render_simtime[i]  = ent && !EntIsDormant(ent) ? NET_VAR(ent, netvar.m_flSimulationTime, float) : 0.0f;
    }
}

std::optional<int> tickFor(CachedEntity *ent)
{
    if (!ent || !current_user_cmd || ent->m_Type() != ENTITY_PLAYER || ent->m_IDX <= 0 || ent->m_IDX >= PLAYER_ARRAY_SIZE)
        return std::nullopt;
    const bool rendered = render_ever && !render_seen.check(RENDER_STALE_MS);
    int tick;
    if (nolerp)
    {
        const float simtime = rendered && render_simtime[ent->m_IDX] > 0.0f ? render_simtime[ent->m_IDX] : CE_FLOAT(ent, netvar.m_flSimulationTime);
        tick                = TIME_TO_TICKS(simtime);
    }
    else
    {
        if (!rendered)
            return std::nullopt;
        tick = TIME_TO_TICKS(render_curtime);
    }
    if (std::abs(tick - current_user_cmd->tick_count) > TIME_TO_TICKS(0.2f))
        return std::nullopt;
    return tick;
}

void levelInit()
{
    render_simtime.fill(0.0f);
    render_ever = false;
}
} // namespace lagcomp
