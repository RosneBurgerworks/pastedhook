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

#include <cstring>

namespace hitrate
{
int count_shots{ 0 };
int count_hits_sniper{ 0 };
int count_hits{ 0 };
int count_hits_head{ 0 };

static constexpr int k_custom_headshot              = 1;
static constexpr int k_custom_headshot_decapitation = 50;
static constexpr int k_ammo_slots                   = 32;
static constexpr unsigned AIMBOT_SHOT_WINDOW_MS     = 300;
static constexpr float OUTCOME_WINDOW               = 1.0f;
static constexpr int PENDING_SHOTS                  = 16;

enum Outcome
{
    outcome_head,
    outcome_body,
    outcome_other,
    outcome_miss,
    outcome_count
};

enum Plan
{
    plan_head_secured,
    plan_head_live,
    plan_body,
    plan_count
};

struct PendingShot
{
    int target{ -1 };
    int plan{ plan_body };
    float fired{ 0.0f };
    bool open{ false };
};

static constexpr const char *k_plan_names[plan_count] = { "head shots, cycle-secured point", "head shots, live point", "body shots" };

static int last_weapon{ -1 };
static int last_clip{ -1 };
static int last_reserve{ -1 };
static bool listening{ false };
static Timer listen_timer{};

static PendingShot pending[PENDING_SHOTS];
static int pending_next{ 0 };
static unsigned long outcomes[plan_count][outcome_count]{};
static unsigned long sniper_head_and_crit{ 0 };
static unsigned long sniper_head_only{ 0 };
static unsigned long sniper_crit_only{ 0 };

int aimbot_target_idx   = -1;
bool aimbot_target_body = false;
bool aimbot_secured     = false;
Timer aimbot_shot{};

static void clearCounters()
{
    count_shots          = 0;
    count_hits           = 0;
    count_hits_sniper    = 0;
    count_hits_head      = 0;
    sniper_head_and_crit = 0;
    sniper_head_only     = 0;
    sniper_crit_only     = 0;
    pending_next         = 0;
    for (auto &slot : pending)
        slot = PendingShot{};
    for (auto &row : outcomes)
        for (auto &cell : row)
            cell = 0;
}

CatCommand clear_hirate("debug_hitrate_clear", "Clear hitrate", []() { clearCounters(); });

CatCommand debug_hitrate("debug_hitrate", "Debug hitrate",
                         []()
                         {
                             int p1 = 0;
                             int p2 = 0;
                             if (count_shots)
                                 p1 = float(count_hits) / float(count_shots) * 100.0f;
                             if (count_hits_sniper)
                                 p2 = float(count_hits_head) / float(count_hits_sniper) * 100.0f;
                             logging::Info("%d / %d (%d%%)", count_hits, count_shots, p1);
                             logging::Info("%d / %d (%d%%)", count_hits_head, count_hits_sniper, p2);
                             for (int plan = 0; plan < plan_count; ++plan)
                             {
                                 const unsigned long *o    = outcomes[plan];
                                 const unsigned long total = o[outcome_head] + o[outcome_body] + o[outcome_other] + o[outcome_miss];
                                 logging::Info("hitrate: aimbot %s: %lu resolved -> %lu headshot, %lu body, %lu other player, %lu miss", k_plan_names[plan], total, o[outcome_head], o[outcome_body], o[outcome_other], o[outcome_miss]);
                             }
                             logging::Info("hitrate: sniper hits %lu headshot and crit, %lu headshot without crit, %lu crit without headshot", sniper_head_and_crit, sniper_head_only, sniper_crit_only);
                         });

CatCommand debug_ammo("debug_ammo", "Debug ammo",
                      []()
                      {
                          for (int i = 0; i < 4; i++)
                          {
                              logging::Info("%d %d", i, CE_INT(LOCAL_E, netvar.m_iAmmo + i * 4));
                          }
                      });

static bool ValidPlayerIdx(int idx)
{
    return idx > 0 && idx < PLAYER_ARRAY_SIZE;
}

static void recordAimbotShot()
{
    PendingShot &slot = pending[pending_next];
    pending_next      = (pending_next + 1) % PENDING_SHOTS;
    if (slot.open)
        ++outcomes[slot.plan][outcome_miss];
    slot.target = aimbot_target_idx;
    slot.plan   = aimbot_target_body ? plan_body : (aimbot_secured ? plan_head_secured : plan_head_live);
    slot.fired  = g_GlobalVars->realtime;
    slot.open   = true;
}

static void resolveShot(int victim, bool headshot)
{
    const float now   = g_GlobalVars->realtime;
    PendingShot *best = nullptr;
    for (auto &slot : pending)
        if (slot.open && now - slot.fired <= OUTCOME_WINDOW && (!best || slot.fired < best->fired))
            best = &slot;
    if (!best)
        return;
    best->open        = false;
    const int outcome = best->target != victim ? outcome_other : (headshot ? outcome_head : outcome_body);
    ++outcomes[best->plan][outcome];
}

static void expireShots()
{
    const float now = g_GlobalVars->realtime;
    for (auto &slot : pending)
        if (slot.open && now - slot.fired > OUTCOME_WINDOW)
        {
            slot.open = false;
            ++outcomes[slot.plan][outcome_miss];
        }
}

void OnShot()
{
    ++count_shots;
    if (!ValidPlayerIdx(aimbot_target_idx) || aimbot_shot.check(AIMBOT_SHOT_WINDOW_MS))
        return;
    recordAimbotShot();
    hacks::shared::anti_anti_aim::onShot(aimbot_target_idx, !aimbot_target_body);
}

void OnHit(int victim, bool headshot, bool crit, bool is_sniper)
{
    ++count_hits;
    if (is_sniper)
    {
        ++count_hits_sniper;
        if (headshot && crit)
            ++sniper_head_and_crit;
        else if (headshot)
            ++sniper_head_only;
        else if (crit)
            ++sniper_crit_only;
    }
    if (headshot)
        ++count_hits_head;
    resolveShot(victim, headshot);
    if (ValidPlayerIdx(victim))
        hacks::shared::anti_anti_aim::onHurt(victim, headshot);
}

void AimbotShot(int idx, bool target_body, bool secured)
{
    aimbot_shot.update();
    aimbot_target_idx  = idx;
    aimbot_target_body = target_body;
    aimbot_secured     = secured && !target_body;
}

static bool shotFired(int previous_clip, int clip, int previous_reserve, int reserve)
{
    if (clip >= 0)
        return previous_clip >= 0 && clip < previous_clip;
    return reserve >= 0 && previous_reserve >= 0 && reserve < previous_reserve;
}

static void listen();

void Update()
{
    if (!listening && listen_timer.test_and_set(1000))
        listen();
    expireShots();
    CachedEntity *weapon = LOCAL_W;
    if (CE_BAD(LOCAL_E) || CE_BAD(weapon) || g_pLocalPlayer->weapon_mode != weapon_hitscan)
    {
        last_weapon = -1;
        return;
    }
    const int clip    = CE_INT(weapon, netvar.m_iClip1);
    const int type    = CE_INT(weapon, netvar.m_iPrimaryAmmoType);
    const int reserve = type >= 0 && type < k_ammo_slots ? CE_INT(LOCAL_E, netvar.m_iAmmo + 4 * type) : -1;
    if (weapon->m_IDX != last_weapon)
    {
        last_weapon  = weapon->m_IDX;
        last_clip    = clip;
        last_reserve = reserve;
        return;
    }
    const bool fired = shotFired(last_clip, clip, last_reserve, reserve);
    last_clip        = clip;
    last_reserve     = reserve;
    if (fired)
        OnShot();
}

static bool isSniperRifle(int class_id)
{
    return class_id == CL_CLASS(CTFSniperRifle) || class_id == CL_CLASS(CTFSniperRifleDecap) || class_id == CL_CLASS(CTFSniperRifleClassic);
}

class HurtListener : public IGameEventListener2
{
public:
    void FireGameEvent(IGameEvent *event) override
    {
        if (!event || std::strcmp(event->GetName(), "player_hurt"))
            return;
        const int local = g_IEngine->GetLocalPlayer();
        if (GetPlayerForUserID(event->GetInt("attacker")) != local)
            return;
        const int victim = GetPlayerForUserID(event->GetInt("userid"));
        if (victim == local || CE_BAD(LOCAL_W) || g_pLocalPlayer->weapon_mode != weapon_hitscan)
            return;
        const int custom    = event->GetInt("custom");
        const bool headshot = custom == k_custom_headshot || custom == k_custom_headshot_decapitation;
        OnHit(victim, headshot, event->GetBool("crit"), isSniperRifle(LOCAL_W->m_iClassID()));
    }
};

HurtListener &listener()
{
    static HurtListener l{};
    return l;
}

static void listen()
{
    static bool refused_reported = false;
    if (listening || !g_IEventManager2)
        return;
    if (g_IEventManager2->FindListener(&listener(), "player_hurt") || g_IEventManager2->AddListener(&listener(), "player_hurt", false))
    {
        listening = true;
        logging::Info("hitrate: listening to player_hurt");
        return;
    }
    if (!refused_reported)
        logging::Info("hitrate: the engine does not know player_hurt yet, retrying every second");
    refused_reported = true;
}

static InitRoutine init(
    []()
    {
        listen();
        EC::Register(EC::LevelInit, listen, "hitrate_listen");
        EC::Register(EC::CreateMove, Update, "hitrate_update");
        EC::Register(
            EC::Shutdown,
            []()
            {
                if (g_IEventManager2)
                    g_IEventManager2->RemoveListener(&listener());
            },
            "shutdown_hitrate");
    });
} // namespace hitrate
