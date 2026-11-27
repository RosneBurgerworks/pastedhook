/*
 * AutoRocketJump.cpp
 * Created on: Nov 27, 2026
 * Ported from GatoPotato658/Unibox
 */

#include "common.hpp"
#include "hacks/AutoRocketJump.hpp"
#include "hacks/tf_weapon_ids.hpp"
#include "prediction.hpp"
#include "trace.hpp"
#include "hooks/HookTools.hpp"

namespace hacks::tf2::autorocketjump
{
static settings::Boolean enabled{ "autorocketjump.enable", "false" };
static settings::Boolean automatic{ "autorocketjump.automatic", "false" };
static settings::Int blast_radius{ "autorocketjump.blast-radius", "121" };
static settings::Int max_ticks{ "autorocketjump.max-ticks", "12" };
static settings::Int timing_offset{ "autorocketjump.timing-offset", "0" };
static settings::Boolean ctap{ "autorocketjump.ctap", "true" };
static settings::Int aim_offset{ "autorocketjump.aim-offset", "40" };

// State machine. -1 means idle; otherwise it counts ticks since committing.
static int frame   = -1;
static int delay   = 0;
static Vector angles{ 0.0f, 0.0f, 0.0f };
static bool running = false;
// Jump is edge triggered. Holding the key must not re-arm the sequence the tick
// after it ends, or it empties the clip into the floor.
static bool prev_jump = false;
// In automatic mode there is no key edge to wait for, so require having left the
// ground since the last attempt instead.
static bool left_ground = true;

bool isRunning()
{
    return running;
}

static void reset()
{
    frame   = -1;
    delay   = 0;
    running = false;
}

static void resetAll()
{
    reset();
    prev_jump   = false;
    left_ground = true;
}

// prediction.cpp keeps its own file-static copy, so resolve one here.
static float worldGravity()
{
    static ConVar *cvar = nullptr;
    if (cvar == nullptr && g_ICvar != nullptr)
        cvar = g_ICvar->FindVar("sv_gravity");
    return cvar != nullptr ? cvar->GetFloat() : 800.0f;
}

static bool onGround(CachedEntity *ent)
{
    return netvar.iFlags && (CE_INT(ent, netvar.iFlags) & FL_ONGROUND);
}

static bool isRocketLauncher(int weapon_id)
{
    using namespace hacks::shared::silent_nonbullet;
    return weapon_id == TF_WEAPON_ROCKETLAUNCHER || weapon_id == TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT ||
           weapon_id == TF_WEAPON_PARTICLE_CANNON;
}

// Where to put the rocket: a point behind us at foot level, opposite the way we
// are trying to move, so the blast pushes us forward rather than straight up.
static Vector aimPointBehind(const Vector &origin, float yaw)
{
    Vector wish{ current_user_cmd->forwardmove, current_user_cmd->sidemove, 0.0f };
    float dir_yaw = yaw;
    if (!wish.IsZero())
    {
        Vector wish_ang;
        VectorAngles(wish, wish_ang);
        dir_yaw = yaw - wish_ang.y;
    }

    Vector forward;
    AngleVectors2(VectorToQAngle(Vector{ 0.0f, dir_yaw, 0.0f }), &forward);
    return origin - forward * (float) *aim_offset;
}

// Steps the rocket tick by tick, tracing each segment against the world.
// Returns the tick it detonates on, or 0 if it does not hit inside the window.
static int simulateRocket(const Vector &start, const Vector &view_angles, float speed, float gravity_mod, int ticks,
                          Vector &impact_out)
{
    Vector forward;
    AngleVectors2(VectorToQAngle(view_angles), &forward);

    const float dt      = g_GlobalVars->interval_per_tick;
    const float gravity = worldGravity() * gravity_mod;

    Vector position = start;
    Vector velocity = forward * speed;

    for (int tick = 1; tick <= ticks; ++tick)
    {
        Vector next = position + velocity * dt;
        velocity.z -= gravity * dt;

        Ray_t ray;
        ray.Init(position, next);
        trace_t tr;
        g_ITrace->TraceRay(ray, MASK_SOLID, &trace::filter_no_player, &tr);
        if (tr.DidHit())
        {
            // Step off the surface so the blast origin is not inside it.
            impact_out = tr.endpos + tr.plane.normal;
            return tick;
        }
        position = next;
    }
    return 0;
}

// Will the blast still reach us by the time it goes off? Simulating our own
// movement matters: by then we have moved, and for an airborne jump we may have
// moved a long way.
static bool blastWillCatchUs(const Vector &impact, int tick)
{
    const float radius = (float) *blast_radius;

    Vector velocity = CE_VECTOR(LOCAL_E, netvar.vVelocity);
    const Vector origin = LOCAL_E->m_vecOrigin();

    if (velocity.IsZero() || tick <= 1)
        return impact.DistTo(origin) < radius;

    const auto minmax = std::make_pair(EntOBBMins(RAW_ENT(LOCAL_E)), EntOBBMaxs(RAW_ENT(LOCAL_E)));
    const float gravity = worldGravity();
    std::vector<Vector> path =
        Predict(LOCAL_E, origin, 0.0f, velocity, Vector(0.0f, 0.0f, -gravity), minmax, tick + 1, false);

    const Vector where = path.empty() ? origin : path[std::min<std::size_t>(tick, path.size() - 1)];
    if (impact.DistTo(where) >= radius)
        return false;

    // A blast through a wall does nothing. Check against the eye, which is
    // roughly what the game's own damage trace uses.
    return IsVectorVisible(impact, where + Vector(0.0f, 0.0f, 48.0f), false, LOCAL_E);
}

static void createMove()
{
    if (!current_user_cmd)
        return;

    if (!*enabled || CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer() || CE_BAD(LOCAL_W))
    {
        resetAll();
        return;
    }

    const int weapon_id = re::C_TFWeaponBase::GetWeaponID(RAW_ENT(LOCAL_W));
    if (!isRocketLauncher(weapon_id))
    {
        resetAll();
        return;
    }

    const bool grounded = onGround(LOCAL_E);
    // Read the player's own jump input before we start rewriting buttons below.
    const bool user_jump = (current_user_cmd->buttons & IN_JUMP) != 0;
    const bool jump_edge = user_jump && !prev_jump;
    if (!grounded)
        left_ground = true;

    // Look for a jump only while idle. Once committed the state machine below
    // owns the next few ticks.
    if (frame == -1)
    {
        // Edge triggered, so holding jump fires once rather than continuously.
        const bool wants_jump = *automatic ? left_ground : jump_edge;
        if (!wants_jump || !grounded || !CanShoot())
        {
            prev_jump = user_jump;
            return;
        }

        float speed = 0.0f, gravity_mod = 0.0f, start_vel = 0.0f;
        if (!GetProjectileData(LOCAL_W, speed, gravity_mod, start_vel) || speed <= 0.0f)
        {
            prev_jump = user_jump;
            return;
        }

        const Vector eye    = g_pLocalPlayer->v_Eye;
        const Vector origin = LOCAL_E->m_vecOrigin();
        const Vector point  = aimPointBehind(origin, current_user_cmd->viewangles.y);

        Vector candidate = CalcAngle(eye, point);
        candidate.z      = 0.0f;
        // Never let the solver hand back something the engine will clamp.
        if (candidate.x > 89.0f)
            candidate.x = 89.0f;

        Vector impact;
        const int hit_tick = simulateRocket(eye, candidate, speed, gravity_mod, *max_ticks, impact);
        if (hit_tick == 0 || !blastWillCatchUs(impact, hit_tick))
        {
            prev_jump = user_jump;
            return;
        }

        angles      = candidate;
        delay       = std::max(hit_tick + *timing_offset, 0);
        frame       = 0;
        left_ground = false; // must leave the ground before automatic mode re-arms

    }

    ++frame;
    // We drive the jump ourselves; a held jump key would desync the timing.
    current_user_cmd->buttons &= ~IN_JUMP;

    if (frame == 1)
    {
        current_user_cmd->buttons |= IN_ATTACK;
        current_user_cmd->buttons &= ~IN_ATTACK2;
        current_user_cmd->viewangles     = angles;
        g_pLocalPlayer->bUseSilentAngles = true;
    }

    // Jump on the tick the rocket lands, so the blast arrives as we leave the
    // ground. Crouching at the same moment is what gains the extra height.
    if (frame - delay == 0 || delay == 0)
    {
        current_user_cmd->buttons |= IN_JUMP;
        if (*ctap)
            current_user_cmd->buttons |= IN_DUCK;
    }

    if (frame >= delay + 3)
        reset();
    else
        running = true;

    prev_jump = user_jump;
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::CreateMove, createMove, "autorocketjump", EC::very_early);
        EC::Register(EC::LevelInit, resetAll, "autorocketjump_levelinit", EC::average);
        EC::Register(EC::LevelShutdown, resetAll, "autorocketjump_shutdown", EC::average);
    });
} // namespace hacks::tf2::autorocketjump
