#include "hacks/SilentNonBullet.hpp"
#include "common.hpp"
#include "hacks/Aimbot.hpp"
#include "hacks/tf_weapon_ids.hpp"
#include "prediction.hpp"
#include "hooks/HookTools.hpp"
#include "igameevents.h"

namespace hacks::shared::silent_nonbullet
{
static settings::Boolean enabled{ "silent-nonbullet.enable", "false" };
static settings::Boolean melee_on{ "silent-nonbullet.melee", "true" };
static settings::Boolean proj_on{ "silent-nonbullet.proj", "true" };
static settings::Boolean flame_on{ "silent-nonbullet.flame", "true" };
static settings::Int fov{ "silent-nonbullet.fov", "15" };
static settings::Boolean vis_only{ "silent-nonbullet.visible", "false" };
static settings::Int flame_cone{ "silent-nonbullet.flame_cone", "45" };
static settings::Int hitbox{ "silent-nonbullet.hitbox", "4" }; // spine_2, chest
static settings::Boolean ignore_invuln{ "silent-nonbullet.ignore-invulnerable", "true" };
static settings::Boolean ignore_cloaked{ "silent-nonbullet.ignore-cloaked", "true" };
static settings::Int target_mode{ "silent-nonbullet.target-mode", "0" };
static settings::Boolean buildings{ "silent-nonbullet.buildings", "false" };
static settings::Int max_distance{ "silent-nonbullet.max-distance", "0" };
static settings::Int melee_range{ "silent-nonbullet.melee-range", "48" };

static int prev_rmb = 0;

enum class WC
{
    None,
    Melee,
    Projectile,
    Flame,
    ChargeProjectile
};

enum TargetMode
{
    kByFov      = 0,
    kByDistance = 1,
    kByHealth   = 2
};

// GetWeaponMode labels slot-2 ball bats melee (BAT_WOOD is included here, BAT_GIFTWRAP is not),
// and does not distinguish bow, sticky or cannon releases from other projectiles.
// It reports jars and cleavers as throwables; this switch groups jars with projectiles and CLEAVER with melee.
// The flame stream falls back to hitscan while FLAME_BALL is a projectile; both use Flame here.
// MECHANICAL_ARM has projectile mode but no launch data, so it cannot supply a predicted point.
static WC classify(int weapon_id)
{
    switch (weapon_id)
    {
    case TF_WEAPON_BAT:
    case TF_WEAPON_BAT_WOOD:
    case TF_WEAPON_BOTTLE:
    case TF_WEAPON_FIREAXE:
    case TF_WEAPON_CLUB:
    case TF_WEAPON_CROWBAR:
    case TF_WEAPON_KNIFE:
    case TF_WEAPON_FISTS:
    case TF_WEAPON_SHOVEL:
    case TF_WEAPON_WRENCH:
    case TF_WEAPON_BONESAW:
    case TF_WEAPON_SWORD:
    case TF_WEAPON_CLEAVER:
    case TF_WEAPON_SLAP:
        return WC::Melee;
    // PDAs and the builder cannot attack, so a click with one out has nothing
    // to aim at. They used to be classified melee, which only burned work.
    case TF_WEAPON_PDA:
    case TF_WEAPON_PDA_ENGINEER_BUILD:
    case TF_WEAPON_PDA_ENGINEER_DESTROY:
    case TF_WEAPON_PDA_SPY:
    case TF_WEAPON_BUILDER:
        return WC::None;
    case TF_WEAPON_COMPOUND_BOW:
    case TF_WEAPON_PIPEBOMBLAUNCHER:
    case TF_WEAPON_CANNON:
        return WC::ChargeProjectile;
    case TF_WEAPON_ROCKETLAUNCHER:
    case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
    case TF_WEAPON_PARTICLE_CANNON:
    case TF_WEAPON_GRENADELAUNCHER:
    case TF_WEAPON_STICKBOMB:
    case TF_WEAPON_CROSSBOW:
    case TF_WEAPON_FLAREGUN:
    case TF_WEAPON_FLAREGUN_REVENGE:
    case TF_WEAPON_DRG_POMSON:
    case TF_WEAPON_SYRINGEGUN_MEDIC:
    case TF_WEAPON_MECHANICAL_ARM:
    case TF_WEAPON_JAR:
    case TF_WEAPON_JAR_MILK:
    case TF_WEAPON_JAR_GAS:
        return WC::Projectile;
    case TF_WEAPON_FLAMETHROWER:
    case TF_WEAPON_FLAMETHROWER_ROCKET:
    case TF_WEAPON_FLAME_BALL:
        return WC::Flame;
    default:
        return WC::None;
    }
}

static constexpr bool shouldWrite(WC wc, int weapon_id, bool lmb_now, bool lmb_prev, bool rmb_now, bool rmb_prev)
{
    switch (wc)
    {
    case WC::Flame:
        return lmb_now;
    case WC::ChargeProjectile:
        return !lmb_now && lmb_prev;
    case WC::Projectile:
        if (weapon_id == TF_WEAPON_JAR || weapon_id == TF_WEAPON_JAR_MILK || weapon_id == TF_WEAPON_JAR_GAS)
            return rmb_now && !rmb_prev;
        [[fallthrough]];
    case WC::Melee:
        return lmb_now && !lmb_prev;
    default:
        return false;
    }
}

// Hitbox centre where one exists, otherwise the entity origin. Buildings have
// no player hitboxes, so they fall back.
static Vector aimPoint(CachedEntity *ent, int hb)
{
    Vector out;
    if (GetHitbox(ent, hb, out))
        return out;
    return ent->m_vecOrigin();
}

static bool targetable(CachedEntity *ent)
{
    if (!ent || ent == LOCAL_E || !ent->m_bEnemy())
        return false;

    if (ent->m_Type() == ENTITY_PLAYER)
    {
        if (!ent->m_bAlivePlayer())
            return false;
        if (*ignore_invuln && IsPlayerInvulnerable(ent))
            return false;
        if (*ignore_cloaked && IsPlayerInvisible(ent))
            return false;
        return true;
    }
    // Buildings only make sense for things that travel.
    return *buildings && ent->m_Type() == ENTITY_BUILDING && ent->m_iHealth() > 0;
}

// Lower is better, so every mode can share one comparison.
static float targetScore(CachedEntity *ent, float fov_deg, const Vector &eye, const Vector &point)
{
    switch (*target_mode)
    {
    case kByDistance:
        return (point - eye).Length();
    case kByHealth:
        return (float) ent->m_iHealth();
    case kByFov:
    default:
        return fov_deg;
    }
}

static void tryAim()
{
    if (!*enabled || !LOCAL_E || !LOCAL_E->m_bAlivePlayer())
        return;
    if (LOCAL_E->m_iTeam() == TEAM_SPEC || (current_user_cmd->buttons & IN_SCORE) || !LOCAL_W)
        return;

    const int weapon_id = re::C_TFWeaponBase::GetWeaponID(RAW_ENT(LOCAL_W));
    const WC wc         = classify(weapon_id);
    if (wc == WC::None || (wc == WC::Melee && !*melee_on) || ((wc == WC::Projectile || wc == WC::ChargeProjectile) && !*proj_on) || (wc == WC::Flame && !*flame_on))
        return;

    const bool lmb_now  = (current_user_cmd->buttons & IN_ATTACK) != 0;
    const bool lmb_prev = g_pLocalPlayer->bAttackLastTick;
    const bool rmb_now  = (current_user_cmd->buttons & IN_ATTACK2) != 0;
    const bool rmb_prev = (prev_rmb & IN_ATTACK2) != 0;
    if (!shouldWrite(wc, weapon_id, lmb_now, lmb_prev, rmb_now, rmb_prev) || hacks::shared::aimbot::isAiming())
        return;

    // Nothing is fired while the weapon is on cooldown, empty or otherwise
    // blocked, so rewriting view angles then is pure noise. PrecalculateCanShoot()
    // runs earlier in CreateMove, so this is current. A charge release is exempt:
    // the shot was already committed when the button went down.
    if (wc != WC::ChargeProjectile && !CanShoot())
        return;

    const bool is_projectile = (wc == WC::Projectile || wc == WC::ChargeProjectile);

    // Launch data depends only on the weapon, so resolve it once rather than
    // per candidate. A weapon with no launch data (the Short Circuit) can never
    // produce a predicted point, so stop here instead of looping.
    float speed = 0.0f, gravity = 0.0f, start_vel = 0.0f;
    if (is_projectile)
    {
        if (!GetProjectileData(LOCAL_W, speed, gravity, start_vel) || speed <= 0.0f)
            return;
    }

    const Vector eye       = g_pLocalPlayer->v_Eye;
    const int hb           = (*hitbox >= 0 && *hitbox < hitbox_t::HITBOXES_SIZE) ? *hitbox : (int) hitbox_t::spine_2;
    const float range_max  = (float) *max_distance;
    const float melee_max  = (float) *melee_range;

    CachedEntity *best = nullptr;
    float best_score   = 0.0f;
    Vector best_point{ 0.0f, 0.0f, 0.0f };

    for (auto const &p : entity_cache::valid_ents)
    {
        if (!targetable(p))
            continue;

        const Vector body = aimPoint(p, hb);
        if (range_max > 0.0f && (body - eye).Length() > range_max)
            continue;

        Vector point = body;
        if (is_projectile)
        {
            const auto predicted = ProjectilePrediction(p, hb, speed, gravity, PlayerGravityMod(p), start_vel);
            // A failed prediction returns a zero vector pair; aiming at it would
            // point at the map origin.
            if (predicted.second.IsZero())
                continue;
            point = predicted.second;
        }
        else if (wc == WC::Melee)
        {
            // Measured to the hitbox, not the feet: an enemy standing above or
            // below you is reachable while their origin is not.
            if ((body - eye).Length() > melee_max)
                continue;
        }
        else if (wc == WC::Flame)
        {
            Vector to = body - eye;
            float len = to.Length();
            if (len < 1.0f)
                continue;
            Vector fwd = to * (1.0f / len);
            Vector cur_fwd;
            AngleVectors2(VectorToQAngle(current_user_cmd->viewangles), &cur_fwd);
            float dot = fwd.x * cur_fwd.x + fwd.y * cur_fwd.y + fwd.z * cur_fwd.z;
            if (dot > 1.0f)
                dot = 1.0f;
            if (dot < -1.0f)
                dot = -1.0f;
            float angle = acosf(dot) * 57.29577951308232f;
            if (angle > (float) *flame_cone)
                continue;
        }

        // Check against where we will actually aim. For a projectile the lead
        // point can sit well away from the target.
        if (*vis_only && !IsVectorVisible(eye, point, false, LOCAL_E))
            continue;

        const float fov_deg = GetFov(current_user_cmd->viewangles, eye, point);
        if (fov_deg > (float) *fov)
            continue;

        const float score = targetScore(p, fov_deg, eye, point);
        if (!best || score < best_score)
        {
            best_score = score;
            best       = p;
            best_point = point;
        }
    }

    if (!best)
        return;
    Vector to       = best_point - eye;
    const float len = to.Length();
    if (len < 1.0f)
        return;
    Vector fwd = to * (1.0f / len);
    Vector snap;
    VectorAngles(fwd, snap);
    current_user_cmd->viewangles     = snap;
    g_pLocalPlayer->bUseSilentAngles = true;
}

static void cm_callback()
{
    if (!current_user_cmd)
        return;
    tryAim();
    // Record every command, including releases with no eligible target.
    prev_rmb = current_user_cmd->buttons & IN_ATTACK2;
}

void CreateMove()
{
    cm_callback();
}

void Reset()
{
    prev_rmb = 0;
}

class LifeEventListener : public IGameEventListener2
{
    void FireGameEvent(IGameEvent *event) override
    {
        if (event && GetPlayerForUserID(event->GetInt("userid")) == g_IEngine->GetLocalPlayer())
            Reset();
    }
};

static LifeEventListener &listener()
{
    static LifeEventListener instance{};
    return instance;
}

void InitRoutine()
{
    EC::Register(EC::CreateMove, CreateMove, "silent-nonbullet", EC::very_late);
    EC::Register(EC::CreateMoveWarp, CreateMove, "silent-nonbullet", EC::very_late);
    EC::Register(EC::LevelInit, Reset, "silent-nonbullet", EC::average);
    EC::Register(EC::LevelShutdown, Reset, "silent-nonbullet", EC::average);
    g_IEventManager2->AddListener(&listener(), "player_death", false);
    g_IEventManager2->AddListener(&listener(), "player_spawn", false);
    EC::Register(EC::Shutdown, []() { g_IEventManager2->RemoveListener(&listener()); }, "silent-nonbullet", EC::average);
}

static ::InitRoutine init(InitRoutine);
} // namespace hacks::shared::silent_nonbullet
