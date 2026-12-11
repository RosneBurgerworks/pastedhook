/*
 * hitrate.cpp
 *
 *  Created on: Aug 16, 2017
 *      Author: nullifiedcat
 */

#include "common.hpp"
#include <hacks/Aimbot.hpp>
#include <settings/Bool.hpp>
#include "MiscTemporary.hpp"
#include "init.hpp"
#include "AntiAntiAim.hpp"
#include "hitrate.hpp"

namespace hitrate
{
int lastammo{ 0 };
int lastweapon{ -1 };

int count_shots{ 0 };
int count_hits_sniper{ 0 };
int count_hits{ 0 };
int count_hits_head{ 0 };

CatCommand clear_hirate("debug_hitrate_clear", "Clear hitrate",
                        []()
                        {
                            count_shots       = 0;
                            count_hits        = 0;
                            count_hits_sniper = 0;
                            count_hits_head   = 0;
                        });

CatCommand debug_hitrate("debug_hitrate", "Debug hitrate",
                         []()
                         {
                             int p1 = 0;
                             int p2 = 0;
                             if (count_shots)
                             {
                                 p1 = float(count_hits) / float(count_shots) * 100.0f;
                             }
                             if (count_hits)
                             {
                                 p2 = float(count_hits_head) / float(count_hits) * 100.0f;
                             }
                             logging::Info("%d / %d (%d%%)", count_hits, count_shots, p1);
                             logging::Info("%d / %d (%d%%)", count_hits_head, count_hits_sniper, p2);
                         });

CatCommand debug_ammo("debug_ammo", "Debug ammo",
                      []()
                      {
                          for (int i = 0; i < 4; i++)
                          {
                              logging::Info("%d %d", i, CE_INT(LOCAL_E, netvar.m_iAmmo + i * 4));
                          }
                      });

int aimbot_target_idx   = -1;
bool aimbot_target_body = false;
Timer aimbot_shot{};

static bool ValidPlayerIdx(int idx)
{
    return idx > 0 && idx < PLAYER_ARRAY_SIZE;
}

constexpr unsigned AIMBOT_SHOT_WINDOW_MS = 300;

void OnShot()
{
    ++count_shots;
    if (!ValidPlayerIdx(aimbot_target_idx) || aimbot_shot.check(AIMBOT_SHOT_WINDOW_MS))
        return;
    hacks::shared::anti_anti_aim::onShot(aimbot_target_idx, !aimbot_target_body);
}

void OnHit(bool crit, int idx, bool is_sniper)
{
    idx = GetPlayerForUserID(idx);
    count_hits++;
    if (is_sniper)
        count_hits_sniper++;
    if (crit)
        count_hits_head++;
    if (ValidPlayerIdx(idx))
        hacks::shared::anti_anti_aim::onHurt(idx, crit);
}

void AimbotShot(int idx, bool target_body)
{
    aimbot_shot.update();
    aimbot_target_idx  = idx;
    aimbot_target_body = target_body;
}

void Update()
{
    CachedEntity *weapon = LOCAL_W;
    // Hitscan only
    if (CE_GOOD(weapon) && g_pLocalPlayer->weapon_mode == weapon_hitscan)
    {

        const int weapon_idx = weapon->m_IDX;
        int ammo             = CE_INT(LOCAL_E, netvar.m_iAmmo + 4);
        // Count every hitscan shot, the aimbot's included. The old guard wanted a
        // recent AimbotShot() *and* no aimbot target, but AimbotShot() sets the
        // timer and the target together, so those could never both hold and this
        // never ran: count_shots stayed 0, so hitrate had a zero denominator. A
        // weapon switch changes which ammo pool we read, so re-baseline
        // across one rather than mistaking the step for a shot.
        if (weapon_idx != lastweapon)
            lastweapon = weapon_idx;
        else if (ammo < lastammo)
            OnShot();
        lastammo = ammo;
    }
}

class HurtListener : public IGameEventListener
{
public:
    virtual void FireGameEvent(KeyValues *event)
    {
        if (!event)
            return;
        const char *name = event->GetName();
        if (!name || strcmp("player_hurt", name))
            return;
        if (GetPlayerForUserID(event->GetInt("attacker")) == g_IEngine->GetLocalPlayer())
        {
            if (CE_GOOD(LOCAL_W) && (LOCAL_W->m_iClassID() == CL_CLASS(CTFSniperRifle) || LOCAL_W->m_iClassID() == CL_CLASS(CTFSniperRifleDecap)))
                OnHit(event->GetBool("crit"), event->GetInt("userid"), true);
            else if (CE_GOOD(LOCAL_W) && g_pLocalPlayer->weapon_mode == weapon_hitscan)
                OnHit(false, event->GetInt("userid"), false);
        }
    }
};

HurtListener &listener()
{
    static HurtListener l{};
    return l;
}

InitRoutine init(
    []()
    {
        g_IGameEventManager->AddListener(&listener(), false);
        EC::Register(
            EC::Shutdown, []() { g_IGameEventManager->RemoveListener(&listener()); }, "shutdown_hitrate");
    });
} // namespace hitrate
