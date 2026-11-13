/*
 * AutoFocus.cpp
 *
 * Hitman's Heatmaker Focus, spent as soon as the meter fills.
 */

#include <settings/Bool.hpp>
#include "common.hpp"

namespace hacks::tf2::autofocus
{
static settings::Boolean enable{ "auto-focus.enable", "0" };
static settings::Boolean zoomed_only{ "auto-focus.zoomed-only", "1" };

// Focus has no command of its own: the game watches for IN_RELOAD on a tick where the rifle's
// meter is full and starts the drain from there. So there is nothing to call, only a button to
// set - and IN_RELOAD is otherwise inert on a sniper rifle, which has no clip to reload, so
// setting it costs nothing on the ticks where the rest of the conditions are not met.
static void CreateMove()
{
    if (!enable)
        return;
    if (CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer() || CE_BAD(LOCAL_W))
        return;
    // The Heatmaker has a client class to itself, so this covers its strange/festivized versions too
    if (LOCAL_W->m_iClassID() != CL_CLASS(CTFSniperRifleDecap))
        return;
    // Bail out rather than read offset 0 (the vtable pointer) as a meter if the lookup failed
    if (netvar.m_flRageMeter <= 0 || netvar.m_bRageDraining <= 0)
        return;
    // Already burning it. The meter still reads full for the first moments of the drain, so
    // without this the button would stay held down for that whole window for nothing.
    if (CE_BYTE(LOCAL_E, netvar.m_bRageDraining) || HasCondition<TFCond_FocusBuff>(LOCAL_E))
        return;
    if (CE_FLOAT(LOCAL_E, netvar.m_flRageMeter) < 100.0f)
        return;
    // Focus drains on a timer once started, so spending it the instant the meter fills throws it
    // away when there is nobody to shoot. Waiting for the scope is a cheap stand-in for "in a fight".
    if (zoomed_only && !g_pLocalPlayer->bZoomed)
        return;
    current_user_cmd->buttons |= IN_RELOAD;
}

static InitRoutine EC([]() { EC::Register(EC::CreateMove, CreateMove, "AutoFocus", EC::average); });
} // namespace hacks::tf2::autofocus
