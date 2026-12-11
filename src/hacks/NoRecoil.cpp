/*
 * NoRecoil.cpp
 *
 *  Created on: Dec 10, 2026
 *      Author: HappyKuro
 *
 */

#include "hacks/NoRecoil.hpp"
#include "common.hpp"
#include "hacks/Aimbot.hpp"
#include "hooks/HookTools.hpp"
#include "nospread.hpp"
#include <settings/Bool.hpp>
#include <settings/Float.hpp>

namespace hacks::tf2::norecoil
{
static settings::Boolean enable{ "norecoil.enable", "false" };
static settings::Float scale{ "norecoil.scale", "1.0" };
static settings::Boolean hitscan_on{ "norecoil.hitscan", "true" };
static settings::Boolean projectile_on{ "norecoil.projectile", "true" };
static settings::Boolean continuous{ "norecoil.continuous", "false" };
static settings::Float max_punch{ "norecoil.max-punch", "15" };
static settings::Boolean debug{ "norecoil.debug", "false" };

static bool wrote{ false };
static unsigned long stat_commands{ 0 };
static Vector last_punch{ 0.0f, 0.0f, 0.0f };

bool WroteThisCommand()
{
    return wrote;
}

// The command fires if the attack button is on it and the weapon is off
// cooldown. Rapid fire weapons keep firing through the cooldown read, so they
// count whenever the button is down. Charge weapons (bow, sticky, cannon) fire
// on release, which this stage cannot see - norecoil.continuous covers them,
// and their punch is nil anyway.
static bool firingThisCommand()
{
    if (!(current_late_user_cmd->buttons & IN_ATTACK))
        return false;
    return CanShoot() || isRapidFire(RAW_ENT(LOCAL_W));
}

void CreateMoveLate()
{
    wrote = false;

    if (!*enable || !current_late_user_cmd)
        return;
    // Without the netvar there is no punch to read and nothing to correct.
    if (!netvar.vecPunchAngle)
        return;
    if (CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer() || CE_BAD(LOCAL_W))
        return;
    // An aim module already subtracted punch for this command.
    if (g_pLocalPlayer->bUseSilentAngles || hacks::shared::aimbot::isAiming())
        return;

    const weaponmode mode = g_pLocalPlayer->weapon_mode;
    const bool projectile = mode == weapon_projectile || mode == weapon_throwable;
    if (projectile)
    {
        if (!*projectile_on)
            return;
        // nospread takes punch out along with spread, later in this same stage.
        if (hacks::tf2::nospread::shouldNoSpread(true))
            return;
    }
    else if (mode == weapon_hitscan)
    {
        if (!*hitscan_on)
            return;
    }
    else
        return;

    if (!*continuous && !firingThisCommand())
        return;

    const Vector punch = CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
    if (punch.IsZero(0.001f))
        return;

    // A punch past this is a bad read rather than a view kick: TF2's own kicks
    // are single digit degrees. Correcting by a wrong value would throw the shot
    // further off than leaving it alone, so the read is dropped instead.
    const float cap = *max_punch;
    if (cap > 0.0f && (std::fabs(punch.x) > cap || std::fabs(punch.y) > cap || std::fabs(punch.z) > cap))
    {
        if (*debug)
            logging::Info("norecoil: punch %.2f %.2f %.2f past the %.1f degree cap, left alone", punch.x, punch.y, punch.z, cap);
        return;
    }

    // Not const: FixMovement() takes the pre-change view by non-const reference.
    Vector before = current_late_user_cmd->viewangles;
    Vector out    = before - punch * std::clamp((float) *scale, 0.0f, 1.0f);
    fClampAngle(out);

    current_late_user_cmd->viewangles = out;
    // The move vector was built for `before`; rotate it into the angles actually
    // being sent so the server moves us where the player is pointing.
    FixMovement(*current_late_user_cmd, before);

    wrote      = true;
    last_punch = punch;
    ++stat_commands;
    if (*debug)
        logging::Info("norecoil: punch %.2f %.2f -> view %.2f %.2f", punch.x, punch.y, out.x, out.y);
}

static CatCommand status("norecoil_status", "Print no recoil state",
                         []()
                         {
                             logging::Info("norecoil: %s, scale %.2f, %s", *enable ? "on" : "off", (float) *scale, *continuous ? "every command" : "firing commands only");
                             logging::Info("norecoil: corrected %lu commands, last punch %.2f %.2f %.2f", stat_commands, last_punch.x, last_punch.y, last_punch.z);
                             if (CE_GOOD(LOCAL_E) && netvar.vecPunchAngle)
                             {
                                 const Vector punch = CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
                                 logging::Info("norecoil: punch right now %.2f %.2f %.2f", punch.x, punch.y, punch.z);
                             }
                         });

void InitRoutine()
{
    // late, not very_late: nospread's projectile fixup sits at very_late in this
    // same stage and this has to have made its decision before it runs.
    EC::Register(EC::CreateMoveLate, CreateMoveLate, "norecoil_cml", EC::late);
}

static ::InitRoutine init(InitRoutine);
} // namespace hacks::tf2::norecoil
