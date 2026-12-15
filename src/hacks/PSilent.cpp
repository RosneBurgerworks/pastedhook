/*
 * PSilent.cpp
 *
 *  Created on: Dec 10, 2026
 *  Author: HappyKuro
 *
 */

#include "lagcomp.hpp"
#include "hacks/Keybinds.hpp"
#include "hitrate.hpp"
#include "hacks/PSilent.hpp"
#include "common.hpp"
#include "hacks/Aimbot.hpp"
#include "hacks/Tickbase.hpp"
#include "hacks/Warp.hpp"
#include "hacks/AutoRocketJump.hpp"
#include "PlayerTools.hpp"
#include "MiscTemporary.hpp"
#include "prediction.hpp"
#include "hooks/HookTools.hpp"
#include "igameevents.h"
#include <settings/Bool.hpp>
#include <settings/Int.hpp>
#include <settings/Float.hpp>
#include <vector>

namespace hacks::tf2::psilent
{
static settings::Boolean enable{ "psilent.enable", "false" };
static settings::Button aimkey{ "psilent.key", "<null>" };
static settings::Int aimkey_mode{ "psilent.key-mode", "1" };
static settings::Float fov{ "psilent.fov", "15" };
static settings::Boolean autoshoot{ "psilent.autoshoot", "true" };
static settings::Boolean hitscan_on{ "psilent.hitscan", "true" };
static settings::Boolean projectile_on{ "psilent.projectile", "true" };
static settings::Boolean melee_on{ "psilent.melee", "false" };
static settings::Int hitbox{ "psilent.hitbox", "0" };
static settings::Boolean vis_only{ "psilent.visible-only", "true" };
static settings::Boolean extrapolate{ "psilent.extrapolate", "true" };
static settings::Boolean engine_projpred{ "psilent.engine-prediction", "true" };
static settings::Float max_range{ "psilent.max-range", "4096" };
static settings::Int react_delay{ "psilent.react-delay", "60" };
static settings::Int react_jitter{ "psilent.react-jitter", "40" };
static settings::Int max_choke{ "psilent.max-choke", "1" };
static settings::Boolean fallback_silent{ "psilent.fallback-silent", "false" };
static settings::Boolean ignore_invuln{ "psilent.ignore-invulnerable", "true" };
static settings::Boolean ignore_cloaked{ "psilent.ignore-cloaked", "true" };
static settings::Boolean buildings{ "psilent.buildings", "false" };
static settings::Float weight_fov{ "psilent.weight.fov", "1.0" };
static settings::Float weight_distance{ "psilent.weight.distance", "0.25" };
static settings::Float weight_bone{ "psilent.weight.bone", "0.5" };
static settings::Boolean debug{ "psilent.debug", "false" };

// Scoring weights live here so the candidate loop below stays one expression.
struct score_weights
{
    float crosshair{ 1.0f };
    float distance{ 0.0f };
    float bone{ 0.0f };
};

// Tried in order per entity; the configured hitbox goes in front of it. A bone
// that will not read drops to the next one instead of dropping the candidate,
// and -1 means "no bone", i.e. the entity origin, which is also what buildings
// and NPCs without player hitboxes use.
static constexpr int kBonePriority[]  = { (int) hitbox_t::head, (int) hitbox_t::spine_2, (int) hitbox_t::pelvis, -1 };
static constexpr int kBonePriorities  = (int) (sizeof(kBonePriority) / sizeof(kBonePriority[0]));
// A command that fires is worth looking two ticks ahead for: one for the tick
// the choke costs, one of slack. CanShoot() decides the actual shot.
static constexpr int kShootLookahead  = 2;
// sv_maxusrcmdprocessticks defaults to 24 and CL_SendMove caps new commands at
// 15, so a two command bundle is far inside both; this is only here to stop a
// run of wasted chokes from piling commands up. [B: convar default not read]
static constexpr int kMaxChokeCap     = 6;

struct candidate
{
    CachedEntity *ent{ nullptr };
    int idx{ -1 };
    int hitbox{ -1 };
    int bone_rank{ kBonePriorities };
    Vector point{ 0.0f, 0.0f, 0.0f };
    float fov_deg{ 0.0f };
    float dist_sq{ 0.0f };
    float score{ 0.0f };
    bool valid{ false };
};

// Written by createMove(), read by WantChoke() one frame later. tick is the
// hack's own command counter, so a stale set (a warp burst runs
// EC::CreateMoveWarp and leaves these alone) is recognised instead of used.
static bool have_target{ false };
static bool shoot_soon{ false };
static bool attack_held{ false };
static unsigned long state_tick{ 0 };

// Set by WantChoke() when the engine has been told to choke the command that is
// about to be built, cleared by the createMove() that writes into it.
static bool armed{ false };

// Target tracking for the reaction window.
static int tracked_idx{ -1 };
static Timer acquired{};
static unsigned react_window{ 0 };

// Counters for psilent_status, since none of this can be seen from a menu.
static unsigned long stat_chokes{ 0 };
static unsigned long stat_aims{ 0 };
static unsigned long stat_wasted{ 0 };
static unsigned long stat_yielded{ 0 };
static int stat_last_target{ -1 };

static std::vector<candidate> candidates{};

static void resetTracking()
{
    have_target  = false;
    shoot_soon   = false;
    tracked_idx  = -1;
    react_window = 0;
}

void Reset()
{
    resetTracking();
    armed            = false;
    attack_held      = false;
    state_tick       = 0;
    stat_last_target = -1;
    candidates.clear();
}

// Same semantics as the aimbot's aimkey: no key bound, or mode 0, is always on.
static bool updateKey()
{
    static bool flip              = false;
    static bool pressed_last_tick = false;
    bool allow                    = true;

    if (aimkey && aimkey_mode)
    {
        bool down = aimkey.isKeyDown();
        switch ((int) *aimkey_mode)
        {
        case 1:
            allow = down;
            break;
        case 2:
            allow = !down;
            break;
        case 3:
            if (!pressed_last_tick && down)
                flip = !flip;
            allow = flip;
            break;
        default:
            break;
        }
        hacks::shared::keybinds::Report("Perfect silent", aimkey, hacks::shared::keybinds::FromKeyMode(*aimkey_mode), allow);
        pressed_last_tick = down;
    }
    return allow;
}

// The weapon classes whose shot direction is taken from the command's angles.
// Medigun, PDA, builder and consumables have nothing to aim.
static bool weaponAllowed(weaponmode mode)
{
    switch (mode)
    {
    case weapon_hitscan:
        return *hitscan_on;
    case weapon_projectile:
    case weapon_throwable:
        return *projectile_on;
    case weapon_melee:
        return *melee_on;
    default:
        return false;
    }
}

// CanShoot() answers for the command being built right now. The choke for the
// next command is decided before that command exists, so this reads
// flNextPrimaryAttack against the tickbase the next command will run on.
static bool canShootSoon()
{
    if (CE_BAD(LOCAL_E) || CE_BAD(LOCAL_W))
        return false;
    // An empty clip fires nothing. -1 is "no clip" (melee and the like).
    if (CE_INT(LOCAL_W, netvar.m_iClip1) == 0)
        return false;
    // A minigun that is not fully spun up swallows the attack button.
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFMinigun) && !g_pLocalPlayer->bRevved)
        return false;

    float server_time = (float) CE_INT(LOCAL_E, netvar.nTickBase) * g_GlobalVars->interval_per_tick;
    float next_attack = CE_FLOAT(LOCAL_W, netvar.flNextPrimaryAttack);
    return next_attack <= server_time + (float) kShootLookahead * g_GlobalVars->interval_per_tick;
}

// New target restarts the window with a fresh jitter draw, so the first shot on
// someone is not landed on the frame they became eligible.
static bool reactionElapsed(int idx)
{
    if (idx != tracked_idx)
    {
        tracked_idx  = idx;
        react_window = (unsigned) std::max(0, (int) *react_delay);
        if (*react_jitter > 0)
            react_window += (unsigned) UniformRandomInt(0, std::max(1, (int) *react_jitter));
        acquired.update();
        return react_window == 0;
    }
    return acquired.check(react_window);
}

static bool targetable(CachedEntity *ent)
{
    if (CE_BAD(ent) || ent == LOCAL_E || !ent->m_bEnemy())
        return false;

    if (ent->m_Type() == ENTITY_PLAYER)
    {
        if (!ent->m_bAlivePlayer() || ent->m_iHealth() <= 0)
            return false;
        if (!player_tools::shouldTarget(ent))
            return false;
        if (*ignore_invuln && IsPlayerInvulnerable(ent))
            return false;
        if (*ignore_cloaked && IsPlayerInvisible(ent))
            return false;
        return true;
    }
    return *buildings && ent->m_Type() == ENTITY_BUILDING && ent->m_iHealth() > 0;
}

// Fills hitbox/bone_rank/point with the first bone that reads, point falling
// back to the origin. Returns false only when there is nothing to aim at.
static bool pickBone(CachedEntity *ent, candidate &out)
{
    const int configured = (*hitbox >= 0 && *hitbox < (int) hitbox_t::HITBOXES_SIZE) ? (int) *hitbox : -1;

    if (ent->m_Type() != ENTITY_PLAYER)
    {
        out.hitbox    = -1;
        out.bone_rank = kBonePriorities;
        out.point     = GetBuildingPosition(ent);
        return !out.point.IsZero();
    }

    Vector point;
    if (configured >= 0 && GetHitbox(ent, configured, point))
    {
        out.hitbox    = configured;
        out.bone_rank = 0;
        out.point     = point;
        return true;
    }
    for (int rank = 0; rank < kBonePriorities; ++rank)
    {
        const int bone = kBonePriority[rank];
        if (bone < 0)
            break;
        if (bone == configured)
            continue;
        if (!GetHitbox(ent, bone, point))
            continue;
        out.hitbox    = bone;
        out.bone_rank = rank;
        out.point     = point;
        return true;
    }
    out.hitbox    = -1;
    out.bone_rank = kBonePriorities;
    out.point     = ent->m_vecOrigin();
    return !out.point.IsZero();
}

// Moves the aim point to where the shot will meet the target. Hitscan only
// needs the latency term and only when asked for it; projectiles go through the
// project's own prediction, same calls the aimbot makes.
static bool leadPoint(candidate &c, bool projectile, float speed, float gravity, float start_vel)
{
    if (!projectile)
    {
        if (*extrapolate && c.ent->m_Type() == ENTITY_PLAYER && c.hitbox >= 0)
        {
            Vector predicted = SimpleLatencyPrediction(c.ent, c.hitbox);
            if (!predicted.IsZero())
                c.point = predicted;
        }
        return true;
    }

    if (c.ent->m_Type() == ENTITY_BUILDING)
    {
        if (gravity == 0.0f)
            return true;
        auto result = BuildingPrediction(c.ent, c.point, speed, gravity, start_vel);
        if (result.second.IsZero())
            return false;
        c.point = result.second;
        return true;
    }

    if (c.hitbox < 0)
        return false;
    auto result = *engine_projpred ? ProjectilePrediction_Engine(c.ent, c.hitbox, speed, gravity, PlayerGravityMod(c.ent), start_vel)
                                   : ProjectilePrediction(c.ent, c.hitbox, speed, gravity, PlayerGravityMod(c.ent), start_vel);
    // A failed prediction hands back a zero pair, and aiming at that points at
    // the map origin.
    if (result.second.IsZero())
        return false;
    c.point = result.second;
    return true;
}

// Cheap state gates first, the trace last. Candidates are scored, then walked
// best first and vischecked, so the expensive test runs for as few of them as
// possible.
static candidate selectTarget(bool projectile, float speed, float gravity, float start_vel)
{
    candidate best{};

    const Vector eye    = g_pLocalPlayer->v_Eye;
    const Vector view   = g_pLocalPlayer->v_OrigViewangles;
    const float fov_max = std::clamp((float) *fov, 0.01f, 180.0f);
    float range         = std::max(0.0f, (float) *max_range);
    // A swing that cannot reach hits nothing, so melee is capped by the weapon's
    // own range rather than by the configured one.
    if (g_pLocalPlayer->weapon_mode == weapon_melee)
    {
        const float swing = (float) re::C_TFWeaponBaseMelee::GetSwingRange(RAW_ENT(LOCAL_W));
        if (swing > 0.0f)
            range = range > 0.0f ? std::min(range, swing) : swing;
    }
    const float range_sq = range * range;
    const score_weights weights{ (float) *weight_fov, (float) *weight_distance, (float) *weight_bone };

    candidates.clear();
    for (auto const &ent : entity_cache::valid_ents)
    {
        if (!targetable(ent))
            continue;

        candidate c{};
        c.ent = ent;
        c.idx = ent->m_IDX;
        if (!pickBone(ent, c))
            continue;

        c.dist_sq = c.point.DistToSqr(eye);
        if (range_sq > 0.0f && c.dist_sq > range_sq)
            continue;
        // A point sitting on the eye has no direction to derive angles from.
        if (c.dist_sq < 1.0f)
            continue;

        if (!leadPoint(c, projectile, speed, gravity, start_vel))
            continue;

        // Measured against the point actually aimed at: a projectile's lead can
        // sit well away from the body.
        c.fov_deg = GetFov(view, eye, c.point);
        if (c.fov_deg > fov_max)
            continue;

        // Squared distance keeps its ordering, so the term does not need a sqrt.
        const float fov_term  = c.fov_deg / fov_max;
        const float dist_term = range_sq > 0.0f ? c.dist_sq / range_sq : 0.0f;
        const float bone_term = (float) c.bone_rank / (float) kBonePriorities;
        c.score               = weights.crosshair * fov_term + weights.distance * dist_term + weights.bone * bone_term;
        c.valid               = true;
        candidates.push_back(c);
    }

    if (candidates.empty())
        return best;

    std::sort(candidates.begin(), candidates.end(), [](const candidate &a, const candidate &b) { return a.score < b.score; });

    for (auto const &c : candidates)
    {
        if (*vis_only && !IsVectorVisible(eye, c.point, false, LOCAL_E))
            continue;
        return c;
    }
    return best;
}

static void applyAim(const candidate &c, bool with_attack)
{
    // GetAimAtAngles takes the punch angle out and clamps for us.
    current_user_cmd->viewangles = GetAimAtAngles(g_pLocalPlayer->v_Eye, c.point, LOCAL_E);
    // hooked_methods::CreateMove rotates the move vector against
    // v_OrigViewangles and keeps the engine from adopting these angles into the
    // client's view, which is what makes the write silent locally.
    g_pLocalPlayer->bUseSilentAngles = true;
    if (with_attack)
        current_user_cmd->buttons |= IN_ATTACK;

    stat_last_target = c.idx;
    ++stat_aims;
    if (with_attack && c.ent && c.ent->m_Type() == ENTITY_PLAYER)
    {
        if (auto tick = lagcomp::tickFor(c.ent))
            current_user_cmd->tick_count = *tick;
        hitrate::AimbotShot(c.idx, c.hitbox != (int) hitbox_t::head);
    }
    if (*debug)
        logging::Info("psilent: idx %d hb %d fov %.2f%s", c.idx, c.hitbox, c.fov_deg, with_attack ? " +attack" : "");
}

void CreateMove()
{
    if (!current_user_cmd)
        return;

    const bool was_armed = armed;
    armed                = false;

    // The engine has already committed to choking this command, so keep the
    // hack's own "did we send" bookkeeping (antiaim's fake angle tracking) in
    // step with what the netchannel actually did.
    if (was_armed)
        *bSendPackets = false;

    have_target = false;
    shoot_soon  = false;
    state_tick  = tickcount;
    attack_held = (current_user_cmd->buttons & IN_ATTACK) != 0;

    if (!*enable || CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer() || CE_BAD(LOCAL_W))
    {
        resetTracking();
        return;
    }
    if (LOCAL_E->m_iTeam() == TEAM_SPEC || (current_user_cmd->buttons & (IN_USE | IN_SCORE)) || hacks::tf2::autorocketjump::isRunning())
    {
        resetTracking();
        return;
    }
    if (!updateKey())
    {
        // Released: drop the target so the next one draws a new reaction window.
        resetTracking();
        return;
    }
    if (!weaponAllowed(g_pLocalPlayer->weapon_mode))
    {
        resetTracking();
        return;
    }

    const bool projectile = g_pLocalPlayer->weapon_mode == weapon_projectile || g_pLocalPlayer->weapon_mode == weapon_throwable;
    float speed = 0.0f, gravity = 0.0f, start_vel = 0.0f;
    if (projectile && (!GetProjectileData(LOCAL_W, speed, gravity, start_vel) || speed <= 0.0f))
    {
        // No launch data (Short Circuit and friends) means no predicted point.
        resetTracking();
        return;
    }

    candidate target = selectTarget(projectile, speed, gravity, start_vel);

    // Selection runs every command, enabled or armed or not: WantChoke() has to
    // decide one command ahead of the aim and this is the state it decides on.
    have_target = target.valid && reactionElapsed(target.idx);
    shoot_soon  = canShootSoon();
    if (!target.valid)
        resetTracking();

    // The aimbot writes the same field and ran at EC::late; so do the other
    // silent writers. Never fight them for one command.
    const bool yield = hacks::shared::aimbot::isAiming() || g_pLocalPlayer->bUseSilentAngles;
    if (yield)
    {
        // A choke spent on someone else's shot still bundles that shot, which is
        // the whole point of the choke, so it is not wasted.
        if (was_armed)
            ++stat_yielded;
        return;
    }

    // selectTarget() ran in this command, against this command's view angles and
    // this tick's hitboxes, so its gates are the validation: there is no window
    // between scoring and the write to revalidate across.
    if (was_armed)
    {
        // With autoshoot off the attack has to come from the user, and the
        // command being written is the one that has to carry it.
        const bool firing = *autoshoot || attack_held;
        if (!have_target || !CanShoot() || !firing)
        {
            // The choke is already spent. One tick of command latency, no shot.
            ++stat_wasted;
            return;
        }
        applyAim(target, *autoshoot);
        return;
    }

    // No choke was arranged for this command. Writing the aim anyway is plain
    // silent aim with the one tick flick this module exists to avoid, so it only
    // happens where it was asked for.
    if (!*fallback_silent || !have_target || !CanShoot())
        return;
    if (!*autoshoot && !attack_held)
        return;
    applyAim(target, *autoshoot && attack_held);
}

bool WantChoke()
{
    static bool warned = false;

    // Exactly one of tickbase's branches asks this per CL_Move, and each ask is
    // about the command that call is going to build. An arm left over from a
    // command that never reached createMove() is dropped here.
    armed = false;

    if (!*enable || !g_IEngine->IsInGame())
        return false;
    // Nothing below is usable without the state the last command left behind.
    if (state_tick != tickcount || !have_target || !shoot_soon)
        return false;
    if (!*autoshoot && !attack_held)
        return false;

    if (!hacks::tf2::tickbase::ChokeAvailable())
    {
        if (!warned)
        {
            logging::Info("psilent: CL_Move is not hooked, no command can be choked. sigs::cl_move is dead on this build; psilent.fallback-silent falls back to plain silent aim.");
            warned = true;
        }
        return false;
    }
    if (!g_IBaseClientState)
        return false;

    const int choked = g_IBaseClientState->chokedcommands();
    const int bound  = std::clamp((int) *max_choke, 1, kMaxChokeCap);
    // Negative or absurd means the offset is wrong rather than that we choked;
    // do not stack commands on a reading like that.
    if (choked < 0 || choked >= bound)
        return false;

    armed = true;
    ++stat_chokes;
    return true;
}

class DeathListener : public IGameEventListener2
{
    void FireGameEvent(IGameEvent *event) override
    {
        if (event && GetPlayerForUserID(event->GetInt("userid")) == g_IEngine->GetLocalPlayer())
            Reset();
    }
};

static DeathListener &listener()
{
    static DeathListener instance{};
    return instance;
}

static CatCommand status("psilent_status", "Print perfect silent aim state",
                         []()
                         {
                             logging::Info("psilent: %s, choke path %s", *enable ? "on" : "off", hacks::tf2::tickbase::ChokeAvailable() ? "ready" : "DEAD (sigs::cl_move)");
                             logging::Info("psilent: chokes %lu, aims %lu, wasted %lu, yielded %lu, last target %d", stat_chokes, stat_aims, stat_wasted, stat_yielded, stat_last_target);
                             if (g_IBaseClientState)
                                 logging::Info("psilent: chokedcommands %d, lastoutgoing %d", g_IBaseClientState->chokedcommands(), g_IBaseClientState->lastoutgoingcommand());
                         });

void InitRoutine()
{
    candidates.reserve(32);
    EC::Register(EC::CreateMove, CreateMove, "psilent_cm", EC::very_late);
    EC::Register(EC::LevelInit, Reset, "psilent_levelinit", EC::average);
    EC::Register(EC::LevelShutdown, Reset, "psilent_levelshutdown", EC::average);
    g_IEventManager2->AddListener(&listener(), "player_death", false);
    g_IEventManager2->AddListener(&listener(), "player_spawn", false);
    EC::Register(EC::Shutdown, []() { g_IEventManager2->RemoveListener(&listener()); }, "psilent_shutdown", EC::average);
}

static ::InitRoutine init(InitRoutine);
} // namespace hacks::tf2::psilent
