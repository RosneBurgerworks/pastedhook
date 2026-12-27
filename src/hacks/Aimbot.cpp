/*
 * HAimbot.cpp
 *
 *  Created on: Oct 9, 2016
 *      Author: nullifiedcat
 */

#include "aimcore.hpp"
#include "SetupBonesReconst.hpp"
#include "lagcomp.hpp"
#include "movesim.hpp"
#include "projsolve.hpp"
#include "hacks/Keybinds.hpp"
#include <hacks/Aimbot.hpp>
#include <hacks/CatBot.hpp>
#include <hacks/AntiAim.hpp>
#include <hacks/ESP.hpp>
#include <hacks/Backtrack.hpp>
#include <PlayerTools.hpp>
#include <settings/Bool.hpp>
#include "common.hpp"
#include <targethelper.hpp>
#include "MiscTemporary.hpp"
#include "hitrate.hpp"
#include "FollowBot.hpp"
#include "Warp.hpp"
#include "AntiCheatBypass.hpp"
#include "NavBot.hpp"
#include "velocity.hpp"
#include "prediction.hpp"
#include "hacks/AutoRocketJump.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace hacks::shared::aimbot
{
static settings::Boolean normal_enable{ "aimbot.enable", "false" };
static settings::Button aimkey{ "aimbot.aimkey.button", "<null>" };
static settings::Int aimkey_mode{ "aimbot.aimkey.mode", "1" };
static settings::Boolean autoshoot{ "aimbot.autoshoot", "1" };
static settings::Boolean autoreload{ "aimbot.autoshoot.activate-heatmaker", "false" };
static settings::Boolean autoshoot_disguised{ "aimbot.autoshoot-disguised", "1" };
static settings::Boolean multipoint{ "aimbot.multipoint", "0" };
static settings::Int vischeck_hitboxes{ "aimbot.vischeck-hitboxes", "0" };
static settings::Int hitbox_mode{ "aimbot.hitbox-mode", "2" };
static settings::Float normal_fov{ "aimbot.fov", "0" };
static settings::Int priority_mode{ "aimbot.priority-mode", "0" };
static settings::Boolean wait_for_charge{ "aimbot.wait-for-charge", "0" };
static settings::Boolean wait_for_headshot{ "aimbot.wait-for-headshot", "0" };
static settings::Boolean extinguish_team{ "aimbot.extinguish-team", "0" };
static settings::Boolean prefer_medics{ "aimbot.prefer-medics", "0" };

static settings::Boolean silent{ "aimbot.silent", "1" };
static settings::Boolean target_lock{ "aimbot.lock-target", "false" };
#if ENABLE_VISUALS
static settings::Boolean assistance_only{ "aimbot.assistance.only", "0" };
#endif
static settings::Int hitbox{ "aimbot.hitbox", "0" };
static settings::Boolean zoomed_only{ "aimbot.zoomed-only", "1" };
static settings::Boolean only_can_shoot{ "aimbot.can-shoot-only", "1" };

static settings::Boolean extrapolate{ "aimbot.extrapolate", "0" };
static settings::Int normal_slow_aim{ "aimbot.slow", "0" };
static settings::Int miss_chance{ "aimbot.miss-chance", "0" };

static settings::Boolean projectile_aimbot{ "aimbot.projectile.enable", "true" };
static settings::Float proj_gravity{ "aimbot.projectile.gravity", "0" };
static settings::Float proj_speed{ "aimbot.projectile.speed", "0" };
static settings::Float proj_start_vel{ "aimbot.projectile.initial-velocity", "0" };
static settings::Float bow_autoshoot{ "aimbot.projectile.huntsman-autoshoot", "0" };
static settings::Float sticky_autoshoot{ "aimbot.projectile.sticky-autoshoot", "0.5" };

static settings::Boolean proj_solver{ "aimbot.projectile.solver", "true" };
static settings::Int proj_strafe{ "aimbot.projectile.strafe", "1" };
static settings::Float proj_max_time{ "aimbot.projectile.max-time", "1.5" };
static settings::Boolean proj_splash{ "aimbot.projectile.splash", "true" };
static settings::Int proj_budget{ "aimbot.projectile.solve-budget", "6" };
static settings::Float proj_confident_time{ "aimbot.projectile.confident-time", "0.8" };

static settings::Boolean aimbot_debug{ "aimbot.debug", "0" };

static settings::Boolean auto_spin_up{ "aimbot.auto.spin-up", "0" };
static settings::Float rev_distance{ "aimbot.rev.distance", "1500.0" };
static settings::Boolean minigun_tapfire{ "aimbot.auto.tapfire", "false" };
static settings::Boolean auto_zoom{ "aimbot.auto.zoom", "0" };
static settings::Boolean auto_unzoom{ "aimbot.auto.unzoom", "0" };
static settings::Int zoom_distance{ "aimbot.zoom.distance", "1250" };

static settings::Boolean backtrack_aimbot{ "aimbot.backtrack", "0" };
static settings::Boolean backtrack_last_tick_only{ "aimbot.backtrack.only-last-tick", "true" };
static settings::Boolean backtrack_vischeck_all{ "aimbot.backtrack.vischeck-all", "0" };
static bool force_backtrack_aimbot = false;

static settings::Float max_range{ "aimbot.target.max-range", "4096" };
static settings::Boolean ignore_vaccinator{ "aimbot.target.ignore-vaccinator", "1" };
static settings::Boolean ignore_deadringer{ "aimbot.target.ignore-deadringer", "1" };
static settings::Boolean buildings_sentry{ "aimbot.target.sentry", "1" };
static settings::Boolean buildings_other{ "aimbot.target.other-buildings", "1" };
static settings::Boolean npcs{ "aimbot.target.npcs", "1" };
static settings::Boolean stickybot{ "aimbot.target.stickybomb", "0" };
static settings::Boolean rageonly{ "aimbot.target.ignore-non-rage", "0" };
static settings::Int teammates{ "aimbot.target.teammates", "0" };
static settings::Boolean ignore_cloak{ "aimbot.target.ignore-cloaked-spies", "1" };
static settings::Float target_commit_time{ "aimbot.target.commit-time", "0.15" };

static settings::Int specmode{ "aimbot.spectator-mode", "0" };
static settings::Boolean specenable{ "aimbot.spectator.enable", "0" };
static settings::Float specfov{ "aimbot.spectator.fov", "0" };
static settings::Int specslow{ "aimbot.spectator.slow", "0" };

static settings::Int accuracy_mode{ "aimbot.accuracy.mode", "2" };
static settings::Float accuracy_margin{ "aimbot.accuracy.margin", "0" };
static settings::Float accuracy_spread_conf{ "aimbot.accuracy.spread-confidence", "0.7" };
static settings::Float accuracy_anim_base{ "aimbot.accuracy.animation-base", "1.5" };
static settings::Float accuracy_anim_speed{ "aimbot.accuracy.animation-speed", "2" };
static settings::Float accuracy_comp_error{ "aimbot.accuracy.compensation-error", "0.25" };
static settings::Int point_density{ "aimbot.accuracy.point-density", "2" };
static settings::Boolean head_phases{ "aimbot.accuracy.head-phases", "true" };
static settings::Boolean sniper_full_range{ "aimbot.target.sniper-full-range", "true" };
static settings::Boolean melee_swing_check{ "aimbot.melee.swing-check", "true" };

settings::Boolean engine_projpred{ "aimbot.debug.engine-pp", "1" };

#if ENABLE_VISUALS
static settings::Boolean fov_draw{ "aimbot.fov-circle.enable", "0" };
static settings::Float fovcircle_opacity{ "aimbot.fov-circle.opacity", "0.7" };
#endif

static int slow_aim = 0;
static float fov    = 0.0f;
static bool enable  = false;

static bool projectile_mode        = false;
static bool projectile_required    = false;
static float cur_proj_speed        = 0.0f;
static float cur_proj_grav         = 0.0f;
static float cur_proj_start_vel    = 0.0f;
static bool should_backtrack_cache = false;
static projsolve::Model proj_model{};

static aimcore::Bullet shot_bullet{};
static aimcore::ErrorTuning error_tuning{};

static constexpr int PHASE_MIN_POSES    = 2;
static constexpr int HEAD_RING_STEPS    = 8;
static constexpr int HEAD_RINGS         = 2;
static constexpr float HEAD_RING_STEP   = 1.5f;
static constexpr int HEAD_PATH_TRACES   = 4;
static constexpr int HEAD_POINT_LIMIT   = 2 + HEAD_RINGS * HEAD_RING_STEPS;

static aimcore::Pose phase_poses[aimcore::k_phase_samples];
static int phase_count   = 0;
static int phase_entity  = -1;
static int phase_command = -1;

struct accuracy_stats
{
    unsigned long phase_builds{ 0 };
    unsigned long secured{ 0 };
    unsigned long secured_full{ 0 };
    unsigned long secured_confident{ 0 };
    unsigned long body_fallback{ 0 };
    unsigned long unresolved{ 0 };
    unsigned long surround_rejects{ 0 };
    unsigned long shots_secured{ 0 };
    unsigned long shots_live{ 0 };
    unsigned long coverage[aimcore::k_phase_samples + 1]{};
    double spread_sum{ 0.0 };
    float spread_max{ 0.0f };
    unsigned long spread_samples{ 0 };
    unsigned long live_checks{ 0 };
    unsigned long live_mismatch{ 0 };
    float live_max_delta{ 0.0f };
};
static accuracy_stats accuracy;
static constexpr float LIVE_MATCH_TOLERANCE = 0.01f;

static void logSurroundBoxes()
{
    int specified = 0, other = 0;
    Vector lo_min{ FLT_MAX, FLT_MAX, FLT_MAX }, lo_max{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    Vector hi_min{ FLT_MAX, FLT_MAX, FLT_MAX }, hi_max{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (int i = 1; i <= g_GlobalVars->maxClients; ++i)
    {
        CachedEntity *ent = ENTITY(i);
        if (CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || !ent->m_bAlivePlayer())
            continue;
        Vector lo, hi;
        if (!aimcore::surroundBox(ent, Vector{ 0.0f, 0.0f, 0.0f }, lo, hi))
        {
            ++other;
            continue;
        }
        ++specified;
        VectorMin(lo, lo_min, lo_min);
        VectorMax(lo, lo_max, lo_max);
        VectorMin(hi, hi_min, hi_min);
        VectorMax(hi, hi_max, hi_max);
    }
    if (!specified)
    {
        logging::Info("aimbot accuracy: surround boxes: 0 players with specified bounds, %d without", other);
        return;
    }
    logging::Info("aimbot accuracy: surround boxes: %d players with specified bounds, %d without; mins from (%.2f %.2f %.2f) to (%.2f %.2f %.2f), maxs from (%.2f %.2f %.2f) to (%.2f %.2f %.2f)", specified, other, lo_min.x, lo_min.y, lo_min.z, lo_max.x, lo_max.y, lo_max.z, hi_min.x, hi_min.y, hi_min.z, hi_max.x, hi_max.y, hi_max.z);
}

static_assert(aimcore::k_phase_samples == 8, "logAccuracy prints nine coverage buckets");

static void logAccuracy()
{
    const accuracy_stats &a = accuracy;
    logging::Info("aimbot accuracy: %lu phase builds, %lu head plans secured (%lu covered all phases, %lu confident), %lu body fallbacks, %lu unresolved, %lu rays outside the surround box", a.phase_builds, a.secured, a.secured_full, a.secured_confident, a.body_fallback, a.unresolved, a.surround_rejects);
    logging::Info("aimbot accuracy: shots %lu on secured heads, %lu on live plans; head centre spread across phases mean %.2f max %.2f units over %lu samples", a.shots_secured, a.shots_live, a.spread_samples ? a.spread_sum / (double) a.spread_samples : 0.0, a.spread_max, a.spread_samples);
    logging::Info("aimbot accuracy: phases covered 0..8 = %lu %lu %lu %lu %lu %lu %lu %lu %lu", a.coverage[0], a.coverage[1], a.coverage[2], a.coverage[3], a.coverage[4], a.coverage[5], a.coverage[6], a.coverage[7], a.coverage[8]);
    logging::Info("aimbot accuracy: phase 0 vs live head box %lu checks, %lu over %.2f units, max %.4f", a.live_checks, a.live_mismatch, LIVE_MATCH_TOLERANCE, a.live_max_delta);
    logSurroundBoxes();
}

static CatCommand accuracy_stats_cmd("aimbot_accuracy_stats", "Log the aimbot head-phase and surround-box counters", []() { logAccuracy(); });
static CatCommand accuracy_stats_clear("aimbot_accuracy_stats_clear", "Clear the aimbot accuracy counters", []() { accuracy = accuracy_stats{}; });

static aim_target target_last;
static int committed_idx     = -1;
static float committed_stamp = 0.0f;
static bool aimed_this_tick  = false;
static bool slow_can_shoot  = false;
static int tapfire_delay    = 0;

#if ENABLE_VISUALS
struct draw_state
{
    bool has_target{ false };
    bool confident{ false };
    float clearance{ 0.0f };
    float required{ 0.0f };
    Vector aim_position{ 0.0f, 0.0f, 0.0f };
    Vector target_origin{ 0.0f, 0.0f, 0.0f };
    rgba_t target_color{ colors::white };
    std::vector<Vector> arc{};
    float stamp{ 0.0f };
};

static draw_state draw_live;
static draw_state draw_snapshot;
static std::mutex draw_mutex;

static int prev_mouse_x = 0, prev_mouse_y = 0;
static int cur_mouse_x = 0, cur_mouse_y = 0;
static float last_mouse_check = 0.0f;
static float stop_moving_time = 0.0f;
#endif

static constexpr int HITSCAN_TRACE_BUDGET = 24;
static constexpr int MELEE_SWING_BUDGET   = 12;
static constexpr int MAX_POINTS_PER_BOX   = 8;
static constexpr float MELEE_REACH_SLACK  = 48.0f;
static constexpr int SCAN_BUDGET_HITSCAN  = 64;
static constexpr float FOV_PREGATE_MARGIN = 12.0f;
static constexpr float PROJ_POINT_MARGIN  = 8.0f;
static constexpr float PROJ_SPLASH_MARGIN = 24.0f;
static constexpr float DRAW_STALE_TIME    = 0.5f;
static constexpr int BODY_HITBOX_ORDER[]  = { hitbox_t::spine_2, hitbox_t::spine_1, hitbox_t::spine_3, hitbox_t::spine_0, hitbox_t::pelvis, hitbox_t::head, hitbox_t::upperArm_L, hitbox_t::upperArm_R, hitbox_t::hip_L, hitbox_t::hip_R, hitbox_t::knee_L, hitbox_t::knee_R, hitbox_t::foot_L, hitbox_t::foot_R, hitbox_t::lowerArm_L, hitbox_t::lowerArm_R, hitbox_t::hand_L, hitbox_t::hand_R };

struct shot_plan
{
    Vector point{ 0.0f, 0.0f, 0.0f };
    Vector direction{ 0.0f, 0.0f, 0.0f };
    float clearance{ 0.0f };
    float distance{ 0.0f };
    int hitbox{ -1 };
    bool confident{ false };
    bool valid{ false };
};

static Vector predictEntity(aim_target &target);
static aim_target getTarget(CachedEntity *entity);
static void doSlowAim(Vector &input_angle);
static void doAutoshoot(aim_target target = {});
static bool aim(aim_target target);

static int pointLevel()
{
    int level = std::clamp((int) *point_density, 0, 2);
    if (*multipoint && level < 2)
        level = 2;
    return level;
}

static bool strictAccuracy()
{
    return *accuracy_mode >= 2;
}

static bool rankByClearance()
{
    return *accuracy_mode >= 1;
}

static void refreshErrorTuning()
{
    error_tuning.user              = *accuracy_margin;
    error_tuning.spread_confidence = *accuracy_spread_conf;
    error_tuning.animation_base    = *accuracy_anim_base;
    error_tuning.animation_speed   = *accuracy_anim_speed;
    error_tuning.compensation      = *accuracy_comp_error;
}

static float effectiveTargetingRange()
{
    if (CE_BAD(LOCAL_W))
        return (float) max_range;
    if (GetWeaponMode() == weapon_melee)
        return (float) re::C_TFWeaponBaseMelee::GetSwingRange(RAW_ENT(LOCAL_W));
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFFlameThrower))
        return 310.0f;
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFWeaponFlameBall))
        return 512.0f;
    if (GetWeaponMode() == weapon_hitscan && shot_bullet.valid)
    {
        if (*sniper_full_range && g_pLocalPlayer->holding_sniper_rifle)
            return shot_bullet.reach;
        return std::min((float) max_range, shot_bullet.reach);
    }
    return (float) max_range;
}

static bool playerTeamCheck(CachedEntity *entity)
{
    if ((int) teammates == 2 || (entity->m_bEnemy() && !teammates) || (!entity->m_bEnemy() && teammates) || (CE_GOOD(LOCAL_W) && LOCAL_W->m_iClassID() == CL_CLASS(CTFCrossbow) && entity->m_iHealth() < entity->m_iMaxHealth()))
        return true;
    if (extinguish_team && !entity->m_bEnemy() && HasCondition<TFCond_OnFire>(entity) && CE_GOOD(LOCAL_W) && ATTRIB_HOOK_FLOAT(0.0f, "jarate_duration", RAW_ENT(LOCAL_W), nullptr, true) > 0.0f)
        return true;
    return false;
}

static bool carryingHeatmaker()
{
    return CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 752;
}

static bool headshotMatters()
{
    if (CE_BAD(LOCAL_W))
        return false;
    if (g_pLocalPlayer->holding_sniper_rifle)
        return CanHeadshot();
    return IsAmbassador(LOCAL_W) && AmbassadorCanHeadshot();
}

static bool isGrounded(CachedEntity *ent)
{
    return (CE_INT(ent, netvar.iFlags) & FL_ONGROUND) != 0;
}

static bool wantsSplash(int class_id)
{
    if (class_id == CL_CLASS(CTFRocketLauncher_DirectHit))
        return false;
    return is_rocket(class_id) || class_is(class_id, CL_CLASS(CTFPipebombLauncher), CL_CLASS(CTFGrenadeLauncher), CL_CLASS(CTFCannon));
}

static int notVisibleHitbox(CachedEntity *target, int preferred)
{
    if (target->hitboxes.VisibilityCheck(aimcore::hitboxIndex(target, preferred)))
        return preferred;
    return hitbox_t::spine_1;
}

static int modelHitbox(CachedEntity *target, int semantic)
{
    int index = aimcore::hitboxIndex(target, semantic);
    if (index >= 0)
        return index;
    index = aimcore::hitboxIndex(target, hitbox_t::spine_1);
    if (index >= 0)
        return index;
    return target->hitboxes.GetNumHitboxes() > 0 ? 0 : -1;
}

static int autoHitbox(CachedEntity *target)
{
    int preferred     = hitbox_t::spine_1;
    int target_health = target->m_iHealth();
    int ci            = LOCAL_W->m_iClassID();

    const bool wait_hs_sniper = wait_for_headshot && g_pLocalPlayer->holding_sniper_rifle && g_pLocalPlayer->bZoomed && CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) != 230;
    if (CanHeadshot() || wait_hs_sniper)
    {
        float cdmg = CE_FLOAT(LOCAL_W, netvar.flChargedDamage);
        float bdmg = 50.0f;
        if (carryingHeatmaker())
        {
            bdmg = (bdmg * 0.80f) - 1.0f;
            cdmg = (cdmg * 0.80f) - 1.0f;
        }
        if (HasCondition<TFCond_UberBulletResist>(target))
        {
            bdmg = (bdmg * 0.25f) - 1.0f;
            cdmg = (cdmg * 0.25f) - 1.0f;
        }
        else if (HasCondition<TFCond_SmallBulletResist>(target))
        {
            bdmg = (bdmg * 0.90f) - 1.0f;
            cdmg = (cdmg * 0.90f) - 1.0f;
        }
        else if (IsPlayerInvisible(target))
        {
            bdmg = (bdmg * 0.80f) - 1.0f;
            cdmg = (cdmg * 0.80f) - 1.0f;
        }
        if (std::floor(cdmg) >= target_health || IsPlayerCritBoosted(g_pLocalPlayer->entity) || (target_health <= std::floor(bdmg) && target_health <= 150))
            return hitbox_t::spine_1;
        return hitbox_t::head;
    }

    if (ci == CL_CLASS(CTFCompoundBow))
    {
        float begincharge = CE_FLOAT(g_pLocalPlayer->weapon(), netvar.flChargeBeginTime);
        float charge      = g_GlobalVars->curtime - begincharge;
        int damage        = std::floor(50.0f + 70.0f * fminf(1.0f, charge));
        return damage >= target_health ? hitbox_t::spine_1 : hitbox_t::head;
    }

    if (IsAmbassador(g_pLocalPlayer->weapon()))
    {
        if (target_health <= 18 || IsPlayerCritBoosted(g_pLocalPlayer->entity) || target->m_flDistance() > 1200.0f)
            return hitbox_t::spine_1;
        if (AmbassadorCanHeadshot() || wait_for_headshot)
            return hitbox_t::head;
    }
    else if (ci == CL_CLASS(CTFPipebombLauncher) || is_rocket(ci))
    {
        if (isGrounded(target))
            preferred = notVisibleHitbox(target, hitbox_t::foot_L);
    }
    return preferred;
}

static int closestHitbox(CachedEntity *target)
{
    int closest       = -1;
    float closest_fov = 256.0f;
    for (int i = 0; i < target->hitboxes.GetNumHitboxes(); ++i)
    {
        auto *box = target->hitboxes.GetHitbox(i);
        if (!box)
            continue;
        float score = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, box->center);
        if (score < closest_fov || closest == -1)
        {
            closest     = i;
            closest_fov = score;
        }
    }
    return closest;
}

static int bestHitbox(CachedEntity *target)
{
    switch (*hitbox_mode)
    {
    case 0:
        return modelHitbox(target, autoHitbox(target));
    case 1:
        return closestHitbox(target);
    case 2:
    {
        const int chosen = *hitbox;
        if (chosen >= 0 && chosen < HITBOXES_SIZE)
            return modelHitbox(target, chosen);
        if (chosen >= 0 && chosen < target->hitboxes.GetNumHitboxes())
            return chosen;
        return modelHitbox(target, hitbox_t::spine_1);
    }
    default:
        break;
    }
    return -1;
}

static void updateShouldBacktrack(bool backtrack_available = true)
{
    if (!backtrack_available || hacks::tf2::backtrack::hasData() || projectile_mode || !(*backtrack_aimbot || force_backtrack_aimbot))
        should_backtrack_cache = false;
    else
        should_backtrack_cache = true;
}

static bool shouldBacktrack(CachedEntity *ent)
{
    if (!should_backtrack_cache)
        return false;
    if (ent && ent->m_Type() != ENTITY_PLAYER)
        return false;
    return tf2::backtrack::hasGoodTicks(ent);
}

static int staleTicksFor(CachedEntity *ent)
{
    if (!ent || CE_BAD(ent) || !current_user_cmd)
        return 0;
    if (shouldBacktrack(ent))
        return 0;
    if (auto tick = lagcomp::tickFor(ent))
        return lagcomp::residualFor(*tick);
    return lagcomp::staleTicks();
}

static Vector entityVelocity(CachedEntity *ent)
{
    Vector vel{ 0.0f, 0.0f, 0.0f };
    if (!ent || CE_BAD(ent) || !velocity::EstimateAbsVelocity)
        return vel;
    velocity::EstimateAbsVelocity(RAW_ENT(ent), vel);
    if (!std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z))
        return { 0.0f, 0.0f, 0.0f };
    return vel;
}

static float latencyBoth()
{
    auto *channel = g_IEngine ? g_IEngine->GetNetChannelInfo() : nullptr;
    if (!channel)
        return 0.0f;
    const float total = channel->GetLatency(FLOW_OUTGOING) + channel->GetLatency(FLOW_INCOMING);
    return std::isfinite(total) && total > 0.0f ? total : 0.0f;
}

static Vector aimCompensation(CachedEntity *ent)
{
    if (!ent || CE_BAD(ent))
        return { 0.0f, 0.0f, 0.0f };
    if (*extrapolate && ent->m_Type() == ENTITY_PLAYER && !shouldBacktrack(ent))
    {
        const float latency = latencyBoth();
        if (latency > 0.0f)
            return entityVelocity(ent) * latency;
    }
    const int ticks = staleTicksFor(ent);
    if (ticks <= 0)
        return { 0.0f, 0.0f, 0.0f };
    return entityVelocity(ent) * TICKS_TO_TIME(ticks);
}

static int compensatedTicks(CachedEntity *ent)
{
    if (ent && CE_GOOD(ent) && *extrapolate && ent->m_Type() == ENTITY_PLAYER && !shouldBacktrack(ent))
    {
        const float latency = latencyBoth();
        if (latency > 0.0f)
            return std::max(0, TIME_TO_TICKS(latency));
    }
    return staleTicksFor(ent);
}

static float requiredMargin(CachedEntity *ent, float distance)
{
    const aimcore::Error budget = aimcore::errorBudget(ent, distance, shot_bullet, compensatedTicks(ent), error_tuning);
    return budget.required;
}

static Vector hullOrigin(CachedEntity *ent)
{
    if (shouldBacktrack(ent))
        return re::C_BaseEntity::GetAbsOrigin(RAW_ENT(ent));
    return setupbones_reconst::BuildOrigin(RAW_ENT(ent));
}

static bool rayEntersSurround(CachedEntity *ent, const Vector &probe_origin, const Vector &dir)
{
    if (aimcore::crossesSurround(ent, hullOrigin(ent), probe_origin, dir, shot_bullet.reach))
        return true;
    ++accuracy.surround_rejects;
    return false;
}

static bool evaluateRay(CachedEntity *ent, const Vector &eye, const Vector &probe_origin, const aimcore::Candidate &candidate, bool exact_head, float required, shot_plan &out)
{
    const aimcore::Impact impact = aimcore::firstImpact(ent, probe_origin, candidate.direction);
    if (!impact.hit)
        return false;
    if (exact_head && !impact.head)
        return false;
    if (impact.enter > shot_bullet.reach)
        return false;
    if (!rayEntersSurround(ent, probe_origin, candidate.direction))
        return false;
    if (!aimcore::shotPathClear(ent, eye, eye + candidate.direction * impact.enter, shot_bullet))
        return false;

    out.point     = candidate.point;
    out.direction = candidate.direction;
    out.clearance = impact.clearance;
    out.distance  = candidate.distance;
    out.hitbox    = impact.hitbox;
    out.confident = impact.clearance >= required && impact.enter <= shot_bullet.range;
    out.valid     = true;
    return true;
}

static float centerClearance(CachedEntity *ent, int hb, const Vector &eye, const Vector &compensation)
{
    aimcore::Box box;
    if (!aimcore::resolveBox(ent, hb, box))
        return -1.0f;
    Vector center[aimcore::k_max_points];
    if (aimcore::latticePoints(box, 0, center) <= 0)
        return -1.0f;
    Vector dir       = (center[0] + compensation) - eye;
    const float dist = dir.NormalizeInPlace();
    if (!(dist > 1.0f) || !std::isfinite(dist))
        return -1.0f;
    const aimcore::Probe probe = aimcore::probeBox(box, eye - compensation, dir);
    return probe.hit ? probe.clearance : -1.0f;
}

static int buildHitboxOrder(CachedEntity *ent, int preferred, const Vector &eye, const Vector &compensation, int order[HITBOXES_SIZE], bool allow_head = true)
{
    const int available = std::min((int) ent->hitboxes.GetNumHitboxes(), (int) CACHE_MAX_HITBOXES);
    int count           = 0;

    auto add = [&](int hb)
    {
        if (hb < 0 || hb >= available || count >= HITBOXES_SIZE || !aimcore::hitboxShootable(ent, hb))
            return;
        if (!allow_head && aimcore::isHeadHitbox(ent, hb))
            return;
        for (int i = 0; i < count; ++i)
            if (order[i] == hb)
                return;
        order[count++] = hb;
    };

    add(preferred);
    const int head_of_list = count;

    if (*hitbox_mode == 1)
    {
        for (int i = 0; i < available; ++i)
            add(i);
    }
    else
    {
        for (int hb : BODY_HITBOX_ORDER)
            add(aimcore::hitboxIndex(ent, hb));
        for (int i = 0; i < available; ++i)
            add(i);
    }

    if (rankByClearance() && count - head_of_list > 1)
    {
        float score[HITBOXES_SIZE] = { 0.0f };
        for (int i = head_of_list; i < count; ++i)
            score[i] = centerClearance(ent, order[i], eye, compensation);
        for (int i = head_of_list + 1; i < count; ++i)
        {
            const int carry_box   = order[i];
            const float carry_val = score[i];
            int j                 = i - 1;
            while (j >= head_of_list && score[j] < carry_val)
            {
                score[j + 1] = score[j];
                order[j + 1] = order[j];
                --j;
            }
            score[j + 1] = carry_val;
            order[j + 1] = carry_box;
        }
    }
    return count;
}

static bool resolveHitscanPlayer(CachedEntity *ent, int preferred, const Vector &compensation, float required, shot_plan &out, bool allow_head = true)
{
    const Vector eye          = g_pLocalPlayer->v_Eye;
    const Vector probe_origin = eye - compensation;
    const bool exact_head     = headshotMatters();
    const int level           = pointLevel();

    int order[HITBOXES_SIZE];
    const int boxes = buildHitboxOrder(ent, preferred, eye, compensation, order, allow_head);
    if (boxes <= 0)
        return false;

    shot_plan fallback;
    int budget = HITSCAN_TRACE_BUDGET;

    for (int i = 0; i < boxes && budget > 0; ++i)
    {
        const int hb = order[i];
        aimcore::Box box;
        if (!aimcore::resolveBox(ent, hb, box))
            continue;

        aimcore::Candidate candidates[aimcore::k_max_points];
        const int found = aimcore::rankCandidates(box, eye, compensation, level, candidates);
        if (found <= 0)
            continue;

        const bool exact = exact_head && aimcore::isHeadHitbox(ent, hb);

        const int attempts = std::min(found, MAX_POINTS_PER_BOX);
        for (int c = 0; c < attempts && budget > 0; ++c)
        {
            --budget;
            shot_plan plan;
            if (!evaluateRay(ent, eye, probe_origin, candidates[c], exact, required, plan))
                continue;
            if (!rankByClearance() || plan.confident)
            {
                out = plan;
                return true;
            }
            if (!fallback.valid || plan.clearance > fallback.clearance)
                fallback = plan;
            break;
        }
    }

    if (fallback.valid)
    {
        out = fallback;
        return true;
    }
    return false;
}

static Vector staticAimPoint(CachedEntity *ent, int hb)
{
    switch (ent->m_Type())
    {
    case ENTITY_BUILDING:
        return GetBuildingPosition(ent);
    case ENTITY_NPC:
    {
        auto *box = ent->hitboxes.GetHitbox(std::max(0, ent->hitboxes.GetNumHitboxes() / 2 - 1));
        return box ? box->center : ent->m_vecOrigin();
    }
    default:
    {
        auto *box = ent->hitboxes.GetHitbox(hb);
        return box ? box->center : ent->m_vecOrigin();
    }
    }
}

static Vector predictEntity(aim_target &target)
{
    Vector &result            = target.aim_position;
    const short int curr_type = target.ent->m_Type();

    switch (curr_type)
    {
    case ENTITY_PLAYER:
    {
        if (extrapolate)
            result = SimpleLatencyPrediction(target.ent, target.hitbox);
        else
        {
            auto *box = target.ent->hitboxes.GetHitbox(target.hitbox);
            result    = box ? box->center : target.ent->m_vecOrigin();
        }
        break;
    }
    case ENTITY_BUILDING:
    case ENTITY_NPC:
        result = staticAimPoint(target.ent, target.hitbox);
        break;
    default:
        result = target.ent->m_vecOrigin();
        break;
    }
    result += target.compensation;
    target.distance     = result.DistTo(g_pLocalPlayer->v_Eye);
    target.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, result);
    target.aim_position = result;
    return result;
}

static bool hitscanResolve(aim_target &t)
{
    CachedEntity *ent = t.ent;
    if (!ent)
        return false;

    if (ent->m_Type() == ENTITY_PLAYER)
    {
        shot_plan plan;
        if (!resolveHitscanPlayer(ent, t.hitbox, t.compensation, t.required, plan))
            return false;
        t.hitbox       = plan.hitbox;
        t.aim_position = plan.point;
        t.clearance    = plan.clearance;
        t.distance     = plan.distance;
        t.confident    = plan.confident;
        t.visible      = true;
        t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, plan.point);
        return true;
    }

    const Vector point = predictEntity(t);
    Vector direction   = point - g_pLocalPlayer->v_Eye;
    if (direction.NormalizeInPlace() < 1.0f || !aimcore::shotLandsOn(ent, g_pLocalPlayer->v_Eye, direction, shot_bullet))
        return false;
    t.aim_position = point;
    t.visible      = true;
    t.confident    = true;
    return true;
}

static bool phasesFor(CachedEntity *ent)
{
    const int command = current_user_cmd ? current_user_cmd->command_number : -1;
    if (command != -1 && phase_entity == ent->m_IDX && phase_command == command)
        return phase_count >= PHASE_MIN_POSES;
    phase_entity  = ent->m_IDX;
    phase_command = command;
    phase_count   = aimcore::samplePoses(ent, phase_poses);
    ++accuracy.phase_builds;
    return phase_count >= PHASE_MIN_POSES;
}

static bool phasesCurrent(CachedEntity *ent)
{
    const int command = current_user_cmd ? current_user_cmd->command_number : -1;
    return command != -1 && ent && phase_entity == ent->m_IDX && phase_command == command && phase_count >= PHASE_MIN_POSES;
}

static Vector boxCenter(const aimcore::Box &box)
{
    const Vector mid = (box.lo + box.hi) * 0.5f;
    return box.origin + box.axis[0] * mid.x + box.axis[1] * mid.y + box.axis[2] * mid.z;
}

static bool headPhaseCenter(int hitbox, Vector &center, float &spread)
{
    Vector sum{ 0.0f, 0.0f, 0.0f };
    Vector centers[aimcore::k_phase_samples];
    int found = 0;
    for (int s = 0; s < phase_count && s < aimcore::k_phase_samples; ++s)
    {
        const aimcore::Pose &pose = phase_poses[s];
        if (!pose.valid || hitbox < 0 || hitbox >= pose.count || !pose.box[hitbox].valid)
            continue;
        centers[found] = boxCenter(pose.box[hitbox]);
        sum += centers[found];
        ++found;
    }
    if (found < PHASE_MIN_POSES)
        return false;
    center = sum / (float) found;
    spread = 0.0f;
    for (int i = 0; i < found; ++i)
        spread = std::max(spread, centers[i].DistTo(center));
    return std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z);
}

struct head_choice
{
    Vector world{ 0.0f, 0.0f, 0.0f };
    Vector direction{ 0.0f, 0.0f, 0.0f };
    aimcore::Coverage coverage{};
};

static bool betterHead(const head_choice &a, const head_choice &b)
{
    if (a.coverage.covered != b.coverage.covered)
        return a.coverage.covered > b.coverage.covered;
    return a.coverage.clearance > b.coverage.clearance;
}

static bool applyBodyFallback(aim_target &t)
{
    shot_plan body;
    if (!resolveHitscanPlayer(t.ent, modelHitbox(t.ent, hitbox_t::spine_1), t.compensation, t.required, body, false) || !body.confident)
        return false;
    t.hitbox       = body.hitbox;
    t.aim_position = body.point;
    t.clearance    = body.clearance;
    t.distance     = body.distance;
    t.confident    = true;
    t.secured      = false;
    t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, body.point);
    ++accuracy.body_fallback;
    return true;
}

static void secureHeadshot(aim_target &t)
{
    if (!*head_phases || !t.valid || !t.ent || CE_BAD(t.ent) || t.ent->m_Type() != ENTITY_PLAYER)
        return;
    if (GetWeaponMode() != weapon_hitscan || !headshotMatters() || !aimcore::isHeadHitbox(t.ent, t.hitbox) || shouldBacktrack(t.ent))
        return;
    if (!phasesFor(t.ent))
        return;

    aimcore::Box live;
    if (phase_poses[0].valid && t.hitbox < phase_poses[0].count && phase_poses[0].box[t.hitbox].valid && aimcore::resolveBox(t.ent, t.hitbox, live))
    {
        const float delta = boxCenter(live).DistTo(boxCenter(phase_poses[0].box[t.hitbox]));
        ++accuracy.live_checks;
        if (!(delta <= LIVE_MATCH_TOLERANCE))
            ++accuracy.live_mismatch;
        if (std::isfinite(delta))
            accuracy.live_max_delta = std::max(accuracy.live_max_delta, delta);
    }

    Vector center;
    float spread = 0.0f;
    if (!headPhaseCenter(t.hitbox, center, spread))
        return;
    accuracy.spread_sum += spread;
    accuracy.spread_max = std::max(accuracy.spread_max, spread);
    ++accuracy.spread_samples;

    const Vector eye   = g_pLocalPlayer->v_Eye;
    const Vector probe = eye - t.compensation;

    Vector view = center - probe;
    if (view.NormalizeInPlace() < 1.0f)
        return;
    Vector right(-view.y, view.x, 0.0f);
    if (right.NormalizeInPlace() < 1e-3f)
        right = Vector(1.0f, 0.0f, 0.0f);
    Vector up;
    CrossProduct(right, view, up);
    up.NormalizeInPlace();

    Vector points[HEAD_POINT_LIMIT];
    int point_count       = 0;
    points[point_count++] = center;
    points[point_count++] = t.aim_position - t.compensation;
    for (int ring = 1; ring <= HEAD_RINGS; ++ring)
        for (int step = 0; step < HEAD_RING_STEPS; ++step)
        {
            const float angle     = DEG2RAD(360.0f * (float) step / (float) HEAD_RING_STEPS);
            points[point_count++] = center + (right * std::cos(angle) + up * std::sin(angle)) * (HEAD_RING_STEP * (float) ring);
        }

    head_choice choices[HEAD_POINT_LIMIT];
    int choice_count = 0;
    for (int i = 0; i < point_count; ++i)
    {
        head_choice choice;
        choice.world     = points[i] + t.compensation;
        choice.direction = choice.world - eye;
        if (!(choice.direction.NormalizeInPlace() > 1.0f))
            continue;
        if (!rayEntersSurround(t.ent, probe, choice.direction))
            continue;
        choice.coverage = aimcore::headCoverage(t.ent, phase_poses, phase_count, probe, choice.direction);
        if (!choice.coverage.covered || choice.coverage.enter > shot_bullet.reach)
            continue;
        choices[choice_count++] = choice;
    }
    std::stable_sort(choices, choices + choice_count, betterHead);

    const head_choice *pick = nullptr;
    for (int i = 0; i < choice_count && i < HEAD_PATH_TRACES; ++i)
        if (aimcore::shotPathClear(t.ent, eye, eye + choices[i].direction * choices[i].coverage.enter, shot_bullet))
        {
            pick = &choices[i];
            break;
        }

    const bool full      = pick && pick->coverage.covered == pick->coverage.total;
    const bool confident = full && pick->coverage.clearance >= t.required && pick->coverage.enter <= shot_bullet.range;
    if (pick && pick->coverage.total == aimcore::k_phase_samples)
        ++accuracy.coverage[pick->coverage.covered];

    if (!confident && strictAccuracy() && !*wait_for_headshot && applyBodyFallback(t))
        return;

    if (!pick)
    {
        ++accuracy.unresolved;
        t.confident = false;
        return;
    }

    ++accuracy.secured;
    if (full)
        ++accuracy.secured_full;
    if (confident)
        ++accuracy.secured_confident;
    t.aim_position   = pick->world;
    t.clearance      = pick->coverage.clearance;
    t.distance       = pick->world.DistTo(eye);
    t.fov            = GetFov(g_pLocalPlayer->v_OrigViewangles, eye, pick->world);
    t.confident      = confident;
    t.secured        = true;
    t.coverage       = pick->coverage.covered;
    t.coverage_total = pick->coverage.total;
}

static bool meleeResolve(aim_target &t)
{
    CachedEntity *ent = t.ent;
    if (!ent)
        return false;

    const float range = CE_GOOD(LOCAL_W) ? (float) re::C_TFWeaponBaseMelee::GetSwingRange(RAW_ENT(LOCAL_W)) : 0.0f;
    if (!*melee_swing_check || !(range > 0.0f) || ent->m_Type() != ENTITY_PLAYER)
    {
        const Vector point = predictEntity(t);
        if (!IsEntityVectorVisible(ent, point, true, MASK_SHOT_HULL, nullptr, true))
            return false;
        t.visible   = true;
        t.confident = true;
        return true;
    }

    const Vector eye = g_pLocalPlayer->v_Eye;
    const int level  = pointLevel();
    int budget       = MELEE_SWING_BUDGET;

    int order[HITBOXES_SIZE];
    const int boxes = buildHitboxOrder(ent, t.hitbox, eye, t.compensation, order);

    for (int i = 0; i < boxes && budget > 0; ++i)
    {
        aimcore::Box box;
        if (!aimcore::resolveBox(ent, order[i], box))
            continue;
        aimcore::Candidate candidates[aimcore::k_max_points];
        const int found = aimcore::rankCandidates(box, eye, t.compensation, level, candidates);
        for (int c = 0; c < found && budget > 0; ++c)
        {
            if (candidates[c].distance > range + MELEE_REACH_SLACK)
                continue;
            --budget;
            const Vector angles = GetAimAtAngles(eye, candidates[c].point, LOCAL_E);
            Vector impact;
            if (!aimcore::meleeSwingHits(angles, RAW_ENT(ent), &impact))
                continue;
            t.hitbox       = order[i];
            t.aim_position = candidates[c].point;
            t.clearance    = candidates[c].clearance;
            t.distance     = candidates[c].distance;
            t.confident    = true;
            t.visible      = true;
            t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, eye, candidates[c].point);
            return true;
        }
    }
    return false;
}

static void addAimPoint(std::vector<projsolve::AimPoint> &points, const Vector &offset, bool ground_only, float tolerance)
{
    for (auto const &existing : points)
        if (existing.offset.DistToSqr(offset) < 1.0f)
            return;
    projsolve::AimPoint ap;
    ap.offset      = offset;
    ap.ground_only = ground_only;
    ap.tolerance   = tolerance;
    points.push_back(ap);
}

static void buildProjectileAimPoints(CachedEntity *ent, int hb, std::vector<projsolve::AimPoint> &points)
{
    points.clear();
    const Vector origin  = re::C_BaseEntity::GetAbsOrigin(RAW_ENT(ent));
    const float body_tol = proj_model.hull + PROJ_POINT_MARGIN;
    const int count      = ent->hitboxes.GetNumHitboxes();

    auto push_box = [&](int box_id)
    {
        if (box_id < 0 || box_id >= count)
            return;
        auto *box = ent->hitboxes.GetHitbox(box_id);
        if (!box || !box->bbox)
            return;
        addAimPoint(points, box->center - origin, false, body_tol);
    };

    if (*proj_splash && CE_GOOD(LOCAL_W) && wantsSplash(LOCAL_W->m_iClassID()))
        addAimPoint(points, Vector(0.0f, 0.0f, 0.0f), true, proj_model.hull + PROJ_SPLASH_MARGIN);

    push_box(hb);
    push_box(aimcore::hitboxIndex(ent, hitbox_t::spine_1));
    push_box(aimcore::hitboxIndex(ent, hitbox_t::spine_2));
    push_box(aimcore::hitboxIndex(ent, hitbox_t::pelvis));
    if (*multipoint || *vischeck_hitboxes)
        push_box(aimcore::hitboxIndex(ent, hitbox_t::head));
    if (points.empty())
        addAimPoint(points, Vector(0.0f, 0.0f, 0.0f), false, body_tol);
}

static bool projectileResolve(aim_target &t, bool want_trail, projsolve::Solution *out_solution)
{
    CachedEntity *ent = t.ent;
    if (!ent || !proj_model.valid)
        return false;

    const float delay = projsolve::latencyDelay();
    projsolve::Solution sol;
    bool ok = false;

    if (ent->m_Type() == ENTITY_PLAYER && *proj_solver)
    {
        std::vector<projsolve::AimPoint> points;
        buildProjectileAimPoints(ent, t.hitbox, points);
        const bool grounded = isGrounded(ent);
        std::vector<projsolve::AimPoint> usable;
        usable.reserve(points.size());
        for (auto const &ap : points)
            if (!ap.ground_only || grounded)
                usable.push_back(ap);
        if (usable.empty())
            return false;
        ok = projsolve::solveMoving(proj_model, ent, usable, delay, *proj_max_time, *proj_strafe, want_trail, sol);
    }
    else
        ok = projsolve::solveStatic(proj_model, ent, staticAimPoint(ent, t.hitbox), entityVelocity(ent), delay, proj_model.hull + PROJ_POINT_MARGIN, want_trail, sol);

    if (!ok)
        return false;

    t.aim_position = sol.point;
    t.launch_view  = sol.launch.view;
    t.has_launch   = true;
    t.lead         = sol.lead;
    t.visible      = true;
    t.distance     = sol.point.DistTo(g_pLocalPlayer->v_Eye);
    t.fov          = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, sol.point);

    const float speed  = aimcore::targetSpeed(ent);
    const float budget = std::max(0.0f, (float) *proj_confident_time);
    t.confident        = ent->m_Type() != ENTITY_PLAYER || speed < 20.0f || budget <= 0.0f || sol.lead <= budget;

    if (out_solution)
        *out_solution = std::move(sol);
    return true;
}

static bool waitForChargeBlocks(CachedEntity *entity)
{
    float cdmg  = CE_FLOAT(LOCAL_W, netvar.flChargedDamage) * 3.0f;
    float maxhs = 450.0f;
    if (CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 230 || HasCondition<TFCond_Jarated>(entity))
    {
        cdmg  = int(CE_FLOAT(LOCAL_W, netvar.flChargedDamage) * 1.35f);
        maxhs = 203.0f;
    }
    bool maxCharge = cdmg >= maxhs;
    if (IsPlayerInvisible(entity))
        cdmg = (cdmg * 0.80f) - 1.0f;
    else if (HasCondition<TFCond_UberBulletResist>(entity))
        cdmg = (cdmg * 0.25f) - 1.0f;
    else if (HasCondition<TFCond_SmallBulletResist>(entity))
        cdmg = (cdmg * 0.90f) - 1.0f;

    float hsdmg = 150.0f;
    if (CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 230)
        hsdmg = int(50.0f * 1.35f);

    int health = entity->m_iHealth();
    return !(health <= hsdmg || health <= cdmg || !g_pLocalPlayer->bZoomed || (maxCharge && health > maxhs));
}

static bool resolveHitboxVischeck(CachedEntity *entity, aim_target &t)
{
    if (!*vischeck_hitboxes || GetWeaponMode() == weapon_hitscan || GetWeaponMode() == weapon_melee)
        return true;
    if (*vischeck_hitboxes == 1 && playerlist::AccessData(entity).state != playerlist::k_EState::RAGE)
        return true;
    if (projectile_required)
        return true;

    auto *preferred_box = entity->hitboxes.GetHitbox(t.hitbox);
    if (preferred_box && IsEntityVectorVisible(entity, preferred_box->center, true, MASK_SHOT_HULL, nullptr, true))
        return true;

    const int max_box = entity->hitboxes.GetNumHitboxes();
    int best_box      = -1;
    float best_fov    = FLT_MAX;
    for (int i = 0; i < max_box; ++i)
    {
        if (i == t.hitbox)
            continue;
        auto *box_i = entity->hitboxes.GetHitbox(i);
        if (!box_i)
            continue;
        if (!IsEntityVectorVisible(entity, box_i->center, true, MASK_SHOT_HULL, nullptr, true))
            continue;
        const float score = GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, box_i->center);
        if (score < best_fov)
        {
            best_fov = score;
            best_box = i;
        }
    }
    if (best_box < 0)
        return false;
    t.hitbox = best_box;
    return true;
}

static bool passesTargetFilters(CachedEntity *entity)
{
    const int current_type = entity->m_Type();

    switch (current_type)
    {
    case ENTITY_PLAYER:
    {
        if (entity == LOCAL_E || !entity->m_bAlivePlayer())
            return false;
        if (!playerTeamCheck(entity) || !player_tools::shouldTarget(entity) || IsPlayerInvulnerable(entity))
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        if (rageonly && playerlist::AccessData(entity).state != playerlist::k_EState::RAGE)
            return false;
        if (wait_for_charge && g_pLocalPlayer->holding_sniper_rifle && waitForChargeBlocks(entity))
            return false;

        if (ignore_cloak || ignore_deadringer)
        {
            if (IsPlayerInvisible(entity))
            {
                if (HasWeapon(entity, 59))
                {
                    if (ignore_deadringer)
                        return false;
                }
                else if (ignore_cloak && !HasCondition<TFCond_OnFire>(entity) && !HasCondition<TFCond_CloakFlicker>(entity))
                    return false;
            }
        }
        if (ignore_vaccinator && IsPlayerResistantToCurrentWeapon(entity))
            return false;
        return true;
    }
    case ENTITY_BUILDING:
    {
        if (!(buildings_other || buildings_sentry) || !entity->m_bEnemy())
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        if (!(buildings_other && buildings_sentry))
        {
            if (entity->m_iClassID() == CL_CLASS(CObjectSentrygun))
            {
                if (!buildings_sentry)
                    return false;
            }
            else if (!buildings_other)
                return false;
        }
        return true;
    }
    case ENTITY_NPC:
    {
        if (!npcs || entity->m_iTeam() == LOCAL_E->m_iTeam())
            return false;
        if (entity->m_flDistance() - 40.0f > effectiveTargetingRange())
            return false;
        return true;
    }
    default:
        break;
    }

    if (entity->m_iClassID() == CL_CLASS(CTFGrenadePipebombProjectile))
    {
        if (!stickybot || !(GetWeaponMode() == weapon_hitscan || GetWeaponMode() == weapon_melee))
            return false;
        if (entity->m_flDistance() > effectiveTargetingRange() || !entity->m_bEnemy())
            return false;
        if (CE_INT(entity, netvar.iPipeType) != 1)
            return false;
        Vector velocity;
        velocity::EstimateAbsVelocity(RAW_ENT(entity), velocity);
        if (!velocity.IsZero())
            return false;
        return true;
    }
    return false;
}

static float cheapFov(CachedEntity *entity, int hb)
{
    Vector point;
    if (entity->m_Type() == ENTITY_PLAYER)
    {
        auto *box = entity->hitboxes.GetHitbox(hb);
        point     = box ? box->center : entity->m_vecOrigin();
    }
    else
        point = staticAimPoint(entity, hb);
    return GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, point);
}

static aim_target getTarget(CachedEntity *entity)
{
    PROF_SECTION(PT_aimbot_targetstatecheck);
    aim_target t;
    t.ent = entity;

    if (!passesTargetFilters(entity))
        return t;

    t.compensation = aimCompensation(entity);
    t.required     = requiredMargin(entity, std::max(1.0f, entity->m_flDistance()));

    if (entity->m_Type() == ENTITY_PLAYER)
    {
        t.hitbox = bestHitbox(entity);
        if (!resolveHitboxVischeck(entity, t))
            return t;
    }
    t.valid = true;

    const int mode = GetWeaponMode();
    if (projectile_required)
    {
        if (!projectileResolve(t, false, nullptr))
        {
            t.valid = false;
            return t;
        }
    }
    else if (mode == weapon_hitscan)
    {
        if (!hitscanResolve(t))
        {
            t.valid = false;
            return t;
        }
    }
    else if (mode == weapon_melee)
    {
        if (!meleeResolve(t))
        {
            t.valid = false;
            return t;
        }
    }
    else
    {
        const Vector point = predictEntity(t);
        if (!IsEntityVectorVisible(entity, point, true, MASK_SHOT_HULL, nullptr, true))
        {
            t.valid = false;
            return t;
        }
        t.visible   = true;
        t.confident = true;
    }

    if (fov > 0.0f && t.fov > fov)
        t.valid = false;
    return t;
}

static float scoreTarget(CachedEntity *ent, const aim_target &target)
{
    float scr = 0.0f;
    switch ((int) priority_mode)
    {
    case 0:
        scr = GetScoreForEntity(ent);
        break;
    case 1:
        scr = 360.0f - target.fov;
        break;
    case 2:
        scr = 4096.0f - target.aim_position.DistTo(g_pLocalPlayer->v_Eye);
        break;
    case 3:
        scr = 450.0f - ent->m_iHealth();
        break;
    case 4:
        scr = target.aim_position.DistTo(g_pLocalPlayer->v_Eye);
        break;
    case 5:
        scr = ent->m_iHealth() * 4.0f;
        break;
    default:
        break;
    }
    if (!ent->m_bEnemy() && ent->m_Type() == ENTITY_PLAYER && CE_GOOD(LOCAL_W) && LOCAL_W->m_iClassID() == CL_CLASS(CTFCrossbow))
        scr = ((ent->m_iMaxHealth() - ent->m_iHealth()) / (float) ent->m_iMaxHealth()) * (*priority_mode == 2 ? 16384.0f : 2000.0f);
    if (prefer_medics && ent->m_bEnemy() && ent->m_Type() == ENTITY_PLAYER && CE_INT(ent, netvar.iClass) == tf_medic)
        scr += 40.0f;
    if (strictAccuracy() && !target.confident)
        scr -= 10000.0f;
    return scr;
}

static bool validateTickFOV(tf2::backtrack::BacktrackData &tick)
{
    if (!fov)
        return true;
    for (auto &hb : tick.hitboxes)
        if (GetFov(g_pLocalPlayer->v_OrigViewangles, g_pLocalPlayer->v_Eye, hb.center) < fov + 2.0f)
            return true;
    return false;
}

static bool backtrackBest(CachedEntity *ent, aim_target &out, std::optional<tf2::backtrack::BacktrackData> &chosen)
{
    auto good_ticks_tmp = tf2::backtrack::getGoodTicks(ent);
    if (!good_ticks_tmp)
        return false;

    auto good_ticks = *good_ticks_tmp;
    if (backtrack_last_tick_only)
    {
        good_ticks.clear();
        good_ticks.push_back(good_ticks_tmp->back());
    }

    bool found       = false;
    float best_score = -FLT_MAX;
    for (auto &bt_tick : good_ticks)
    {
        if (!validateTickFOV(bt_tick))
            continue;
        hacks::tf2::backtrack::MoveToTick(bt_tick);
        aim_target candidate = getTarget(ent);
        if (candidate.valid)
        {
            const float score = (candidate.confident ? 1000.0f : 0.0f) + candidate.clearance - candidate.fov;
            if (score > best_score)
            {
                best_score = score;
                out        = candidate;
                chosen     = bt_tick;
                found      = true;
            }
        }
        hacks::tf2::backtrack::RestoreEntity(ent->m_IDX);
    }
    return found;
}

static bool resolveCandidate(CachedEntity *ent, aim_target &out, std::optional<tf2::backtrack::BacktrackData> &tick)
{
    if (shouldBacktrack(ent))
        return backtrackBest(ent, out, tick);
    out = getTarget(ent);
    return out.valid;
}

static aim_target retrieveBestTarget(bool aimkey_state)
{
    if (target_lock && target_last.valid && aimkey_state && CE_GOOD(target_last.ent))
    {
        aim_target locked;
        std::optional<tf2::backtrack::BacktrackData> tick = std::nullopt;
        if (resolveCandidate(target_last.ent, locked, tick))
        {
            if (tick)
                hacks::tf2::backtrack::MoveToTick(*tick);
            return locked;
        }
    }

    struct scan_entry
    {
        CachedEntity *ent;
        float cheap_score;
    };

    std::vector<scan_entry> scan;
    scan.reserve(entity_cache::valid_ents.size());
    const float fov_gate = fov > 0.0f ? fov + FOV_PREGATE_MARGIN : 0.0f;

    for (auto const &ent : entity_cache::valid_ents)
    {
        if (CE_BAD(ent) || !passesTargetFilters(ent))
            continue;
        const int hb         = ent->m_Type() == ENTITY_PLAYER ? bestHitbox(ent) : -1;
        const float cheap_fv = cheapFov(ent, hb);
        if (fov_gate > 0.0f && cheap_fv > fov_gate && !shouldBacktrack(ent))
            continue;
        aim_target probe;
        probe.ent          = ent;
        probe.hitbox       = hb;
        probe.fov          = cheap_fv;
        probe.confident    = true;
        probe.aim_position = staticAimPoint(ent, hb);
        scan.push_back({ ent, scoreTarget(ent, probe) });
    }

    std::stable_sort(scan.begin(), scan.end(), [](const scan_entry &a, const scan_entry &b) { return a.cheap_score > b.cheap_score; });

    int budget = projectile_required ? std::max(1, (int) *proj_budget) : SCAN_BUDGET_HITSCAN;

    float best_score = -FLT_MAX;
    aim_target best;
    std::optional<tf2::backtrack::BacktrackData> best_tick = std::nullopt;

    aim_target previous;
    std::optional<tf2::backtrack::BacktrackData> previous_tick = std::nullopt;
    const bool commit_active = *target_commit_time > 0.0f && committed_idx > 0 && g_GlobalVars->curtime - committed_stamp < *target_commit_time;
    CachedEntity *sticky     = (commit_active && target_last.valid && CE_GOOD(target_last.ent) && target_last.ent->m_IDX == committed_idx) ? target_last.ent : nullptr;

    for (auto const &entry : scan)
    {
        if (budget <= 0)
            break;
        --budget;

        aim_target target;
        std::optional<tf2::backtrack::BacktrackData> temp_tick = std::nullopt;
        if (!resolveCandidate(entry.ent, target, temp_tick))
            continue;

        if (*priority_mode == 6)
        {
            if (temp_tick)
                hacks::tf2::backtrack::MoveToTick(*temp_tick);
            return target;
        }

        const float scr = scoreTarget(entry.ent, target);
        target.score    = scr;
        if (sticky && entry.ent == sticky)
        {
            previous      = target;
            previous_tick = temp_tick;
        }
        if (scr > best_score)
        {
            best_score = scr;
            best       = target;
            best_tick  = temp_tick;
        }
    }

    if (previous.valid && best.valid && best.ent != previous.ent && !(best.confident && !previous.confident))
    {
        best      = previous;
        best_tick = previous_tick;
    }

    if (best.valid && CE_GOOD(best.ent))
    {
        if (!commit_active || best.ent->m_IDX != committed_idx)
        {
            committed_idx   = best.ent->m_IDX;
            committed_stamp = g_GlobalVars->curtime;
        }
    }
    else
        committed_idx = -1;

    if (best.valid && best_tick)
        hacks::tf2::backtrack::MoveToTick(*best_tick);
    return best;
}

static bool shotTrusted(const aim_target &target)
{
    if (!strictAccuracy())
        return true;
    if (!target.valid)
        return true;
    return target.confident;
}

static bool bulletRayOnHitbox(const aim_target &target)
{
    if (!target.ent || CE_BAD(LOCAL_E))
        return false;
    Vector ang = current_user_cmd->viewangles;
    if (netvar.vecPunchAngle)
        ang += CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
    Vector forward;
    AngleVectors2(VectorToQAngle(ang), &forward);
    if (target.ent->m_Type() != ENTITY_PLAYER)
        return aimcore::shotLandsOn(target.ent, g_pLocalPlayer->v_Eye, forward, shot_bullet);

    const Vector eye   = g_pLocalPlayer->v_Eye;
    const Vector probe = eye - target.compensation;
    if (!rayEntersSurround(target.ent, probe, forward))
        return false;
    if (target.secured && phasesCurrent(target.ent))
    {
        const aimcore::Coverage cov = aimcore::headCoverage(target.ent, phase_poses, phase_count, probe, forward);
        if (!cov.covered || cov.enter > shot_bullet.reach)
            return false;
        if (strictAccuracy() && (cov.covered < cov.total || cov.clearance < target.required))
            return false;
        return aimcore::shotPathClear(target.ent, eye, eye + forward * cov.enter, shot_bullet);
    }
    const aimcore::Impact impact = aimcore::firstImpact(target.ent, probe, forward);
    if (!impact.hit || impact.enter > shot_bullet.reach)
        return false;
    if (headshotMatters() && aimcore::isHeadHitbox(target.ent, target.hitbox) && !impact.head)
        return false;
    if (strictAccuracy() && impact.clearance < target.required)
        return false;
    return aimcore::shotPathClear(target.ent, eye, eye + forward * impact.enter, shot_bullet);
}

static bool aim(aim_target target)
{
    if (*miss_chance > 0 && UniformRandomInt(0, 99) < *miss_chance)
        return true;

    Vector angles;
    if (target.has_launch)
    {
        angles = target.launch_view;
        if (netvar.vecPunchAngle && CE_GOOD(LOCAL_E))
            angles -= CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
        fClampAngle(angles);
    }
    else
        angles = GetAimAtAngles(g_pLocalPlayer->v_Eye, target.aim_position, LOCAL_E);

    if (slow_aim)
        doSlowAim(angles);

#if ENABLE_VISUALS
    if (target.ent->m_Type() == ENTITY_PLAYER)
        hacks::shared::esp::SetEntityColor(target.ent, colors::target);
#endif
    current_user_cmd->viewangles = angles;

    if (silent && !slow_aim)
        g_pLocalPlayer->bUseSilentAngles = true;
    if (!shouldBacktrack(target.ent))
        if (auto tick = lagcomp::tickFor(target.ent))
            lagcomp::stamp(*tick);
    aimed_this_tick = true;
    return true;
}

static bool begancharge = false;
static int begansticky  = 0;

static void doAutoshoot(aim_target target)
{
    if (!autoshoot)
        return;
    if (IsPlayerDisguised(g_pLocalPlayer->entity) && !autoshoot_disguised)
        return;

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFCompoundBow) || g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFCannon))
    {
        if (!only_can_shoot && !begancharge)
        {
            current_user_cmd->buttons |= IN_ATTACK;
            begancharge = true;
            return;
        }
        begancharge = false;
        current_user_cmd->buttons &= ~IN_ATTACK;
        hacks::shared::antiaim::SetSafeSpace(5);
        return;
    }
    begancharge = false;

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFPipebombLauncher))
    {
        float chargebegin = CE_FLOAT(LOCAL_W, netvar.flChargeBeginTime);
        float chargetime  = g_GlobalVars->curtime - chargebegin;
        if ((chargetime >= 3.85f * *sticky_autoshoot) && begansticky > 3)
        {
            current_user_cmd->buttons &= ~IN_ATTACK;
            hacks::shared::antiaim::SetSafeSpace(5);
            begansticky = 0;
        }
        else
        {
            current_user_cmd->buttons |= IN_ATTACK;
            begansticky++;
        }
        return;
    }
    begansticky = 0;

    bool attack = true;
    if (g_pLocalPlayer->clazz == tf_class::tf_sniper)
    {
        if (g_pLocalPlayer->holding_sniper_rifle)
        {
            if (zoomed_only && !CanHeadshot())
                attack = false;
            if (wait_for_headshot && target.valid && target.ent->m_Type() == ENTITY_PLAYER && CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) != 230)
            {
                if (LOCAL_W->m_iClassID() == CL_CLASS(CTFSniperRifleClassic))
                {
                    if (!CanHeadshot())
                        attack = false;
                }
                else if (g_pLocalPlayer->bZoomed && !CanHeadshot())
                    attack = false;
            }
        }
    }
    else if (IsAmbassador(g_pLocalPlayer->weapon()))
    {
        if (!AmbassadorCanHeadshot() && (wait_for_charge || wait_for_headshot))
            attack = false;
    }
    else if (slow_aim && !slow_can_shoot)
        attack = false;
    else if (CE_INT(g_pLocalPlayer->weapon(), netvar.m_iClip1) == 0)
        attack = false;

    if (attack && !shotTrusted(target))
        attack = false;

    if (attack && g_pLocalPlayer->weapon_mode == weapon_hitscan && target.valid && !bulletRayOnHitbox(target))
        attack = false;

    if (attack)
    {
        current_user_cmd->buttons |= IN_ATTACK | (*autoreload && carryingHeatmaker() ? IN_RELOAD : 0);
        if (target.valid && g_pLocalPlayer->weapon_mode == weapon_hitscan)
            ++(target.secured ? accuracy.shots_secured : accuracy.shots_live);
        if (target.valid)
            hitrate::AimbotShot(target.ent->m_IDX, !aimcore::isHeadHitbox(target.ent, target.hitbox), target.secured);
        *bSendPackets = true;
    }
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFLaserPointer))
        current_user_cmd->buttons |= IN_ATTACK2;
}

static bool projectileSpecialCases(aim_target target_entity, int weapon_case)
{
    if (weapon_case == CL_CLASS(CTFCompoundBow))
    {
        bool release = false;
        if (autoshoot)
            current_user_cmd->buttons |= IN_ATTACK;
        float begincharge = CE_FLOAT(g_pLocalPlayer->weapon(), netvar.flChargeBeginTime);
        float charge      = begincharge ? g_GlobalVars->curtime - begincharge : 0.0f;
        int damage        = std::floor(50.0f + 70.0f * fminf(1.0f, charge));
        int charge_damage = std::floor(50.0f + 70.0f * fminf(1.0f, charge)) * 3.0f;
        bool charge_ready = (*bow_autoshoot > 0.0f && charge >= *bow_autoshoot) || !wait_for_charge || charge >= 1.0f || damage >= target_entity.ent->m_iHealth() || charge_damage >= target_entity.ent->m_iHealth();
        if (HasCondition<TFCond_Slowed>(LOCAL_E) && (autoshoot || !(current_user_cmd->buttons & IN_ATTACK)) && charge_ready)
            release = true;
        return release;
    }
    if (weapon_case == CL_CLASS(CTFCannon))
    {
        bool release = false;
        if (autoshoot)
            current_user_cmd->buttons |= IN_ATTACK;
        float detonate_time = CE_FLOAT(LOCAL_W, netvar.flDetonateTime);
        if (detonate_time > g_GlobalVars->curtime)
        {
            if (wait_for_charge)
            {
                const float flight      = target_entity.lead > 0.0f ? target_entity.lead : target_entity.aim_position.DistTo(g_pLocalPlayer->v_Eye) / std::max(1.0f, cur_proj_speed);
                const float best_charge = flight + 0.1f;
                if (detonate_time - g_GlobalVars->curtime <= best_charge)
                    release = true;
            }
            else
                release = true;
        }
        return release;
    }
    if (weapon_case == CL_CLASS(CTFPipebombLauncher))
    {
        float chargebegin = CE_FLOAT(LOCAL_W, netvar.flChargeBeginTime);
        float chargetime  = g_GlobalVars->curtime - chargebegin;
        doAutoshoot();
        bool currently_charging_pipe = chargetime < 6.0f && chargetime && chargebegin;
        if (!(current_user_cmd->buttons & IN_ATTACK) && currently_charging_pipe)
        {
            aim(target_entity);
            return false;
        }
        return true;
    }
    return true;
}

static bool hitscanSpecialCases(aim_target target_entity, int weapon_case)
{
    if (weapon_case != CL_CLASS(CTFMinigun))
        return false;
    if (!minigun_tapfire)
    {
        doAutoshoot(target_entity);
        return true;
    }
    const int tapfire_ent_idx = target_entity.ent ? target_entity.ent->m_IDX : -1;
    static int tapfire_ent    = -2;
    if (tapfire_ent_idx != tapfire_ent)
    {
        tapfire_ent   = tapfire_ent_idx;
        tapfire_delay = 0;
    }
    tapfire_delay++;
    if (17 <= tapfire_delay || target_entity.ent->m_flDistance() <= 1250.0f)
    {
        doAutoshoot(target_entity);
        tapfire_delay = 0;
    }
    return true;
}

static void doAutoZoom(bool target_found)
{
    bool is_idle = target_found ? false : hacks::shared::followbot::isIdle();
    auto nearest = hacks::tf2::NavBot::getNearestPlayerDistance();
    static Timer zoom_time{};

    if (g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFMinigun) && (target_found || (*rev_distance && nearest.second <= *rev_distance)))
    {
        if (target_found)
            zoom_time.update();
        if (!g_pLocalPlayer->bRevved || !g_pLocalPlayer->bRevving)
            current_user_cmd->buttons |= IN_ATTACK2;
    }
    else if (auto_spin_up && g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFMinigun))
    {
        if (target_found)
            zoom_time.update();
        if (is_idle || !zoom_time.check(3000))
            current_user_cmd->buttons |= IN_ATTACK2;
        return;
    }

    if (auto_zoom && g_pLocalPlayer->holding_sniper_rifle && (target_found || is_idle || nearest.second < *zoom_distance))
    {
        if (target_found)
            zoom_time.update();
        if (!g_pLocalPlayer->bZoomed)
            current_user_cmd->buttons |= IN_ATTACK2;
    }
    else if (!target_found && nearest.second >= *zoom_distance)
    {
        if (auto_unzoom && g_pLocalPlayer->holding_sniper_rifle && g_pLocalPlayer->bZoomed && zoom_time.check(3000))
            current_user_cmd->buttons |= IN_ATTACK2;
    }
}

static void doSlowAim(Vector &input_angle)
{
    auto viewangles = current_user_cmd->viewangles;
    if (netvar.vecPunchAngle)
        viewangles -= CE_VECTOR(LOCAL_E, netvar.vecPunchAngle);
    Vector slow_delta = { 0.0f, 0.0f, 0.0f };

    if (viewangles != input_angle)
    {
        slow_delta = input_angle - viewangles;
        while (slow_delta.y > 180.0f)
            slow_delta.y -= 360.0f;
        while (slow_delta.y < -180.0f)
            slow_delta.y += 360.0f;

        Vector step = slow_delta / slow_aim;
        input_angle = viewangles + step;
        slow_delta -= step;
        fClampAngle(input_angle);
    }
    slow_can_shoot = std::abs(slow_delta.y) < 0.17f && std::abs(slow_delta.x) < 0.17f;
}

static bool updateAimkey()
{
    static bool aimkey_flip       = false;
    static bool pressed_last_tick = false;
    static bool last_allow_aimkey = true;
    bool allow_aimkey             = true;

    if (aimkey && aimkey_mode)
    {
        bool key_down = aimkey.isKeyDown();
        switch ((int) aimkey_mode)
        {
        case 1:
            allow_aimkey = key_down;
            break;
        case 2:
            allow_aimkey = !key_down;
            break;
        case 3:
            if (!pressed_last_tick && key_down)
                aimkey_flip = !aimkey_flip;
            allow_aimkey = aimkey_flip;
            break;
        default:
            break;
        }
        hacks::shared::keybinds::Report("Aimbot", aimkey, hacks::shared::keybinds::FromKeyMode(*aimkey_mode), allow_aimkey);
        if (!autoshoot && CE_GOOD(LOCAL_W) && (LOCAL_W->m_iClassID() == CL_CLASS(CTFCompoundBow) || LOCAL_W->m_iClassID() == CL_CLASS(CTFCannon)))
        {
            if (!allow_aimkey && last_allow_aimkey)
            {
                allow_aimkey      = true;
                last_allow_aimkey = false;
            }
            else
                last_allow_aimkey = allow_aimkey;
        }
        else
            last_allow_aimkey = allow_aimkey;
        pressed_last_tick = key_down;
    }
    return allow_aimkey;
}

#if ENABLE_VISUALS
static bool mouseMoving()
{
    if ((g_GlobalVars->curtime - last_mouse_check) < 0.02f)
        SDL_GetMouseState(&prev_mouse_x, &prev_mouse_y);
    else
    {
        SDL_GetMouseState(&cur_mouse_x, &cur_mouse_y);
        last_mouse_check = g_GlobalVars->curtime;
    }
    if (prev_mouse_x != cur_mouse_x || prev_mouse_y != cur_mouse_y)
        stop_moving_time = g_GlobalVars->curtime + 0.5f;
    return g_GlobalVars->curtime <= stop_moving_time;
}
#endif

static bool shouldAim()
{
    if (current_user_cmd->buttons & IN_USE)
        return false;
    if (hacks::tf2::autorocketjump::isRunning())
        return false;
    if (g_pLocalPlayer->using_action_slot_item)
        return false;
    if (!g_pLocalPlayer->weapon() || g_pLocalPlayer->weapon()->m_iClassID() == CL_CLASS(CTFKnife) || CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 237 || CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == 265)
        return false;
    if (CE_BYTE(g_pLocalPlayer->entity, netvar.m_bCarryingObject))
        return false;
    if (CE_BYTE(g_pLocalPlayer->entity, netvar.m_bFeignDeathReady))
        return false;
    if (g_pLocalPlayer->holding_sapper)
        return false;
    if (HasCondition<TFCond_Bonked>(g_pLocalPlayer->entity))
        return false;
    if (HasCondition<TFCond_Taunting>(g_pLocalPlayer->entity))
        return false;
    if (IsPlayerInvisible(g_pLocalPlayer->entity))
        return false;
    if (LOCAL_W->m_iClassID() == CL_CLASS(CTFMinigun) && CE_INT(LOCAL_E, netvar.m_iAmmo + 4) == 0)
        return false;
#if ENABLE_VISUALS
    if (assistance_only && !mouseMoving())
        return false;
#endif
    return true;
}

static void spectatorUpdate()
{
    switch (*specmode)
    {
    default:
    case 0:
        break;
    case 1:
        if (g_pLocalPlayer->spectator_state == g_pLocalPlayer->FIRSTPERSON)
        {
            enable   = *specenable;
            slow_aim = *specslow;
            fov      = *specfov;
        }
        break;
    case 2:
        if (g_pLocalPlayer->spectator_state != g_pLocalPlayer->NONE)
        {
            enable   = *specenable;
            slow_aim = *specslow;
            fov      = *specfov;
        }
        break;
    }
}

#if ENABLE_VISUALS
static void buildDrawState(const aim_target &target)
{
    draw_live = draw_state{};
    if (!*aimbot_debug || !target.valid || CE_BAD(target.ent))
        return;

    draw_live.has_target    = true;
    draw_live.confident     = target.confident;
    draw_live.clearance     = target.clearance;
    draw_live.required      = target.required;
    draw_live.aim_position  = target.aim_position;
    draw_live.target_origin = target.ent->m_vecOrigin();
    draw_live.target_color  = colors::EntityF(target.ent);
    draw_live.stamp         = g_GlobalVars->curtime;

    if (projectile_required && proj_model.valid)
    {
        aim_target copy = target;
        projsolve::Solution sol;
        if (projectileResolve(copy, true, &sol))
            draw_live.arc = std::move(sol.projectile_path);
    }
}

static void publishDrawState()
{
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_snapshot = draw_live;
}
#endif

static void createMoveInner()
{
    enable          = *normal_enable;
    slow_aim        = *normal_slow_aim;
    fov             = *normal_fov;
    aimed_this_tick = false;

    bool aimkey_status = updateAimkey();

    if (*specmode != 0)
        spectatorUpdate();

    if (!enable || !LOCAL_E->m_bAlivePlayer() || !g_pLocalPlayer->entity || !aimkey_status || !shouldAim())
    {
        target_last.valid = false;
        return;
    }
    if (*only_can_shoot && !slow_aim && !CanShoot())
    {
        target_last.valid = false;
        return;
    }

    doAutoZoom(false);
    if (hacks::tf2::antianticheat::enabled)
        fov = std::min(fov > 0.0f ? fov : FLT_MAX, 10.0f);

    refreshErrorTuning();
    shot_bullet = aimcore::localBullet();

    bool should_bt      = hacks::tf2::backtrack::backtrackEnabled();
    int weapon_mode     = g_pLocalPlayer->weapon_mode;
    projectile_mode     = false;
    projectile_required = false;
    proj_model          = projsolve::Model{};

    switch (weapon_mode)
    {
    case weapon_hitscan:
    {
        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        secureHeadshot(target_last);
        if (target_last.valid)
        {
            aim(target_last);
            if (*auto_zoom)
                doAutoZoom(true);
            int weapon_case = LOCAL_W->m_iClassID();
            if (!hitscanSpecialCases(target_last, weapon_case))
                doAutoshoot(target_last);
        }
        break;
    }
    case weapon_melee:
    {
        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        if (target_last.valid)
        {
            aim(target_last);
            doAutoshoot(target_last);
        }
        break;
    }
    case weapon_projectile:
    case weapon_throwable:
    {
        if (!projectile_aimbot)
            break;
        projectile_required = true;
        projectile_mode     = GetProjectileData(g_pLocalPlayer->weapon(), cur_proj_speed, cur_proj_grav, cur_proj_start_vel);
        if (!projectile_mode || !projsolve::modelFor(g_pLocalPlayer->weapon(), proj_model))
        {
            projectile_required = false;
            target_last.valid   = false;
            return;
        }
        if (proj_speed)
            cur_proj_speed = *proj_speed;
        if (proj_gravity)
            cur_proj_grav = *proj_gravity;
        if (proj_start_vel)
            cur_proj_start_vel = *proj_start_vel;
        projsolve::applyOverrides(proj_model, *proj_speed, *proj_gravity, *proj_start_vel);

        updateShouldBacktrack(should_bt);
        target_last = retrieveBestTarget(aimkey_status);
        if (target_last.valid)
        {
            int weapon_case = g_pLocalPlayer->weapon()->m_iClassID();
            if (projectileSpecialCases(target_last, weapon_case))
            {
                aim(target_last);
                doAutoshoot(target_last);
            }
        }
        break;
    }
    }
}

static void createMove()
{
    createMoveInner();
#if ENABLE_VISUALS
    buildDrawState(target_last);
    publishDrawState();
#endif
}

static void createMoveWarp()
{
    createMove();
}

bool isAiming()
{
    return aimed_this_tick;
}

CachedEntity *CurrentTarget()
{
    return target_last.valid ? target_last.ent : nullptr;
}

static void reset()
{
    target_last         = {};
    committed_idx       = -1;
    committed_stamp     = 0.0f;
    projectile_mode     = false;
    projectile_required = false;
    proj_model          = projsolve::Model{};
    shot_bullet         = aimcore::Bullet{};
    phase_entity        = -1;
    phase_command       = -1;
    phase_count         = 0;
#if ENABLE_VISUALS
    draw_live = draw_state{};
    {
        std::lock_guard<std::mutex> lock(draw_mutex);
        draw_snapshot = draw_state{};
    }
#endif
}

#if ENABLE_VISUALS
static void drawAimDebug()
{
    draw_state snap;
    {
        std::lock_guard<std::mutex> lock(draw_mutex);
        snap = draw_snapshot;
    }
    if (!snap.has_target)
        return;
    if (g_GlobalVars && g_GlobalVars->curtime - snap.stamp > DRAW_STALE_TIME)
        return;

    const rgba_t marker = snap.confident ? colors::green : colors::yellow;

    Vector screen, oscreen;
    if (draw::WorldToScreen(snap.aim_position, screen))
    {
        draw::Rectangle(screen.x - 2, screen.y - 2, 4, 4, marker);
        if (draw::WorldToScreen(snap.target_origin, oscreen))
            draw::Line(oscreen.x, oscreen.y, screen.x - oscreen.x, screen.y - oscreen.y, snap.target_color, 0.5f);
    }

    Vector prev;
    bool have_prev = false;
    for (auto const &point : snap.arc)
    {
        Vector cur;
        if (!draw::WorldToScreen(point, cur))
        {
            have_prev = false;
            continue;
        }
        if (have_prev)
            draw::Line(prev.x, prev.y, cur.x - prev.x, cur.y - prev.y, colors::yellow, 0.5f);
        prev      = cur;
        have_prev = true;
    }

    AddSideString(strfmt("aim: clear %.1f / need %.1f%s", snap.clearance, snap.required, snap.confident ? "" : " (held)").get(), marker);
}

static void drawText()
{
    if (!enable)
        return;

    if (fov_draw && float(fov) > 0.0f && float(fov) < 180.0f)
    {
        if (CE_GOOD(LOCAL_E) && LOCAL_E->m_bAlivePlayer())
        {
            rgba_t color = colors::gui;
            color.a      = float(fovcircle_opacity);

            const int width  = draw::width;
            const int height = draw::height;
            if (width <= 0 || height <= 0)
                return;

            float mon_fov  = (float(width) / float(height) / (4.0f / 3.0f));
            float fov_real = RAD2DEG(2 * atanf(mon_fov * tanf(DEG2RAD(draw::fov / 2))));
            float radius   = tan(DEG2RAD(float(fov)) / 2) / tan(DEG2RAD(fov_real) / 2) * (width);

            draw::Circle(width / 2, height / 2, radius, color, 1, 100);
        }
    }

    if (!aimbot_debug)
        return;
    drawAimDebug();
}
#endif

static void rvarCallback(settings::VariableBase<float> &, float after)
{
    force_backtrack_aimbot = after >= 200.0f;
}

static InitRoutine EC(
    []()
    {
        hacks::tf2::backtrack::latency.installChangeCallback(rvarCallback);
        EC::Register(EC::LevelInit, reset, "INIT_Aimbot", EC::average);
        EC::Register(EC::LevelShutdown, reset, "RESET_Aimbot", EC::average);
        EC::Register(EC::CreateMove, createMove, "CM_Aimbot", EC::late);
        EC::Register(EC::CreateMoveWarp, createMoveWarp, "CMW_Aimbot", EC::late);
#if ENABLE_VISUALS
        EC::Register(EC::Draw, drawText, "DRAW_Aimbot", EC::average);
#endif
    });

} // namespace hacks::shared::aimbot
