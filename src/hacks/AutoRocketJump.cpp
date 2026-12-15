#include "common.hpp"
#include "hacks/Keybinds.hpp"
#include "hacks/AutoRocketJump.hpp"
#include "hacks/tf_weapon_ids.hpp"
#include "hacks/Warp.hpp"
#include "hacks/Tickbase.hpp"
#include "MiscTemporary.hpp"
#include "trace.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace hacks::tf2::autorocketjump
{
static settings::Boolean enabled{ "autorocketjump.enable", "false" };
static settings::Boolean automatic{ "autorocketjump.automatic", "false" };
static settings::Button key{ "autorocketjump.key", "<null>" };
static settings::Int mode{ "autorocketjump.mode", "0" };
static settings::Int aim_offset{ "autorocketjump.aim-offset", "30" };
static settings::Int timing_offset{ "autorocketjump.timing-offset", "0" };

constexpr float JUMP_SPEED          = 289.0f;
constexpr float SELF_BLAST_RADIUS   = 121.0f;
constexpr float FIRE_FORWARD        = 23.5f;
constexpr float FIRE_SIDE           = 12.0f;
constexpr float FIRE_UP_STANDING    = -3.0f;
constexpr float FIRE_UP_DUCKED      = 8.0f;
constexpr float AIM_TRACE_LENGTH    = 2000.0f;
constexpr float AIM_NEAR_FRACTION   = 0.1f;
constexpr float PUSH_Z_BIAS         = 10.0f;
constexpr float HULL_HALF_WIDTH     = 24.0f;
constexpr float HULL_STANDING       = 82.0f;
constexpr float HULL_DUCKED         = 62.0f;
constexpr float DUCK_LIFT           = HULL_STANDING - HULL_DUCKED;
constexpr float MAX_PITCH           = 89.0f;
constexpr float MAX_FLIGHT          = 600.0f;
constexpr float MIN_PUSH_UP         = 0.5f;
constexpr float GROUND_PROBE_UP     = 24.0f;
constexpr float GROUND_PROBE_DOWN   = 96.0f;
constexpr float LATERAL_MARGIN      = 0.5f;
constexpr float HALF_TURN           = 3.14159265f;
constexpr float QUARTER_TURN        = HALF_TURN * 0.5f;
constexpr int BEGGARS_BAZOOKA       = 730;
constexpr int SOLVE_PASSES          = 4;
constexpr int MAX_BURST             = 8;
constexpr int DUCK_HOLD_EXTRA       = 2;
constexpr std::size_t CHOKE_HISTORY = 16;

enum Mode
{
    MODE_SYNC = 0,
    MODE_CTAP = 1
};

struct Body
{
    Vector origin;
    Vector velocity;
    bool airborne;
    bool ducked;
};

struct Setup
{
    Body fire;
    Vector view_offset;
    float ground_z;
    bool jump_on_fire;
    std::optional<Vector> travel;
    float camera_yaw;
    float side;
    float speed;
    int burst;
};

struct Shot
{
    Vector blast;
    int flight;
};

struct Plan
{
    Vector angles;
    Vector blast;
    int flight;
    int jump_step;
    int hold_until;
};

struct Sequence
{
    bool active;
    int step;
    int tickbase;
    float offset;
    Setup setup;
    Plan plan;
    CachedEntity *weapon;
};

static Sequence seq{};
static bool prev_user_jump = false;
static bool prev_key       = false;
static bool rearmed        = true;
static bool pending        = false;
static bool last_cmd_jump  = false;
static int choke_run       = 0;
static std::array<int, CHOKE_HISTORY> choke_history{};
static std::size_t choke_slot = 0;

bool isRunning()
{
    return seq.active;
}

static void endSequence()
{
    seq.active = false;
    seq.weapon = nullptr;
}

static void resetAll()
{
    endSequence();
    prev_user_jump = false;
    prev_key       = false;
    rearmed        = true;
    pending        = false;
    last_cmd_jump  = false;
    choke_run      = 0;
    choke_history.fill(0);
    choke_slot = 0;
}

static float gravity()
{
    static ConVar *sv_gravity = nullptr;
    if (!sv_gravity && g_ICvar)
        sv_gravity = g_ICvar->FindVar("sv_gravity");
    return sv_gravity ? sv_gravity->GetFloat() : 800.0f;
}

static bool viewModelFlipped()
{
    static ConVar *cl_flipviewmodels = nullptr;
    if (!cl_flipviewmodels && g_ICvar)
        cl_flipviewmodels = g_ICvar->FindVar("cl_flipviewmodels");
    const bool player_flip = cl_flipviewmodels && cl_flipviewmodels->GetBool();
    return re::C_TFWeaponBase::IsViewModelFlipped(RAW_ENT(LOCAL_W)) != player_flip;
}

static float fireSide()
{
    if ((int) ATTRIB_HOOK_FLOAT(0.0f, "centerfire_projectile", RAW_ENT(LOCAL_W), nullptr, true) == 1)
        return 0.0f;
    return viewModelFlipped() ? -FIRE_SIDE : FIRE_SIDE;
}

static bool holdingLauncher()
{
    if (CE_BAD(LOCAL_E) || !LOCAL_E->m_bAlivePlayer() || CE_BAD(LOCAL_W))
        return false;
    if (CE_INT(LOCAL_W, netvar.iItemDefinitionIndex) == BEGGARS_BAZOOKA)
        return false;
    using namespace hacks::shared::silent_nonbullet;
    const int id = re::C_TFWeaponBase::GetWeaponID(RAW_ENT(LOCAL_W));
    return id == TF_WEAPON_ROCKETLAUNCHER || id == TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT || id == TF_WEAPON_PARTICLE_CANNON;
}

static bool canStart(int flags)
{
    if (!(flags & FL_ONGROUND) || (flags & (FL_DUCKING | FL_INWATER)))
        return false;
    if (CE_BYTE(LOCAL_E, netvar.movetype) != MOVETYPE_WALK)
        return false;
    if (HasCondition<TFCond_Taunting>(LOCAL_E) || HasCondition<TFCond_HalloweenKart>(LOCAL_E))
        return false;
    if (g_pLocalPlayer->using_action_slot_item)
        return false;
    if (hacks::tf2::warp::in_warp || hacks::tf2::tickbase::shifting)
        return false;
    if (!CanShoot())
        return false;
    return !netvar.m_iClip1 || CE_INT(LOCAL_W, netvar.m_iClip1) > 0;
}

static int burst()
{
    int peak = choke_run;
    for (const int run : choke_history)
        peak = std::max(peak, run);
    return 1 + std::min(peak, MAX_BURST);
}

static std::optional<Vector> travelDirection()
{
    const float forward = current_user_cmd->forwardmove;
    const float side    = current_user_cmd->sidemove;
    if (std::fabs(forward) < 1.0f && std::fabs(side) < 1.0f)
        return std::nullopt;
    const float yaw = DEG2RAD(g_pLocalPlayer->v_OrigViewangles.y) - std::atan2(side, forward);
    return Vector{ std::cos(yaw), std::sin(yaw), 0.0f };
}

static void advance(Body &body, bool jump, bool duck, float dt, float g)
{
    if (!body.airborne && jump)
    {
        body.airborne   = true;
        body.velocity.z = JUMP_SPEED;
    }
    else if (body.airborne && duck && !body.ducked)
    {
        body.ducked = true;
        body.origin.z += DUCK_LIFT;
    }
    body.origin.x += body.velocity.x * dt;
    body.origin.y += body.velocity.y * dt;
    if (body.airborne)
    {
        body.origin.z += (body.velocity.z - 0.5f * g * dt) * dt;
        body.velocity.z -= g * dt;
    }
}

static Body bodyAfter(const Setup &s, int jump_step, int commands)
{
    const float dt = g_GlobalVars->interval_per_tick;
    const float g  = gravity();
    Body body      = s.fire;
    for (int i = 1; i <= commands; ++i)
        advance(body, !s.jump_on_fire && i == jump_step, i >= jump_step, dt, g);
    return body;
}

static int jumpStepFor(const Setup &s, int flight)
{
    if (s.jump_on_fire)
        return 0;
    return std::clamp(flight - s.burst - 1 + *timing_offset, 1, std::max(1, flight - 1));
}

static Vector spawnOffset(const Vector &angles, float side, bool ducked)
{
    Vector forward, right, up;
    AngleVectors3(VectorToQAngle(angles), &forward, &right, &up);
    return forward * FIRE_FORWARD + right * side + up * (ducked ? FIRE_UP_DUCKED : FIRE_UP_STANDING);
}

static Vector groundBelow(const Vector &spot, float ground_z)
{
    const Vector top{ spot.x, spot.y, ground_z + GROUND_PROBE_UP };
    const Vector bottom{ spot.x, spot.y, ground_z - GROUND_PROBE_DOWN };
    trace_t tr;
    Ray_t ray;
    ray.Init(top, bottom);
    g_ITrace->TraceRay(ray, MASK_PLAYERSOLID, &trace::filter_no_player, &tr);
    if (tr.startsolid || !tr.DidHit())
        return Vector{ spot.x, spot.y, ground_z };
    return tr.endpos;
}

static Vector aimAt(const Setup &s, const Vector &eye, const Vector &target)
{
    const Vector delta = target - eye;
    const float reach  = std::hypot(delta.x, delta.y);
    float yaw;
    if (reach > std::fabs(s.side) + LATERAL_MARGIN)
        yaw = std::atan2(delta.y, delta.x) + std::asin(s.side / reach);
    else
    {
        float toward;
        if (reach > LATERAL_MARGIN)
            toward = std::atan2(delta.y, delta.x);
        else if (s.travel)
            toward = std::atan2(-s.travel->y, -s.travel->x);
        else
            toward = DEG2RAD(s.camera_yaw) + HALF_TURN;
        yaw = toward + (s.side < 0.0f ? -QUARTER_TURN : QUARTER_TURN);
    }

    const float along = delta.x * std::cos(yaw) + delta.y * std::sin(yaw);
    const float drop  = -delta.z;
    const float span  = std::hypot(along, drop);
    const float lift  = s.fire.ducked ? FIRE_UP_DUCKED : FIRE_UP_STANDING;
    float pitch       = std::atan2(drop, along);
    if (span > std::fabs(lift))
        pitch += std::asin(lift / span);

    return Vector{ std::clamp(RAD2DEG(pitch), -MAX_PITCH, MAX_PITCH), std::remainder(RAD2DEG(yaw), 360.0f), 0.0f };
}

static std::optional<Shot> simulateShot(const Setup &s, const Vector &eye, const Vector &angles)
{
    trace_t tr;
    Ray_t ray;

    ray.Init(eye, eye + spawnOffset(angles, s.side, s.fire.ducked));
    g_ITrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &trace::filter_no_player, &tr);
    const Vector spawn = tr.endpos;

    Vector forward;
    AngleVectors2(VectorToQAngle(angles), &forward);
    const Vector far_point = eye + forward * AIM_TRACE_LENGTH;
    ray.Init(eye, far_point);
    g_ITrace->TraceRay(ray, MASK_SOLID, &trace::filter_no_player, &tr);
    Vector dir = (tr.fraction > AIM_NEAR_FRACTION ? tr.endpos : far_point) - spawn;
    if (dir.NormalizeInPlace() < 1.0f)
        return std::nullopt;

    ray.Init(spawn, spawn + dir * MAX_FLIGHT);
    g_ITrace->TraceRay(ray, MASK_SOLID, &trace::filter_no_player, &tr);
    if (tr.startsolid)
        return Shot{ spawn, 1 };
    if (!tr.DidHit())
        return std::nullopt;

    const float per_tick = s.speed * g_GlobalVars->interval_per_tick;
    const int flight     = std::max(1, (int) std::ceil(spawn.DistTo(tr.endpos) / per_tick));
    return Shot{ tr.endpos + tr.plane.normal, flight };
}

static bool blastLaunches(const Vector &blast, const Body &body, bool need_ducked)
{
    if (!body.airborne || (need_ducked && !body.ducked))
        return false;

    const float height = body.ducked ? HULL_DUCKED : HULL_STANDING;
    const Vector mins  = body.origin + Vector{ -HULL_HALF_WIDTH, -HULL_HALF_WIDTH, 0.0f };
    const Vector maxs  = body.origin + Vector{ HULL_HALF_WIDTH, HULL_HALF_WIDTH, height };
    const Vector nearest{ std::clamp(blast.x, mins.x, maxs.x), std::clamp(blast.y, mins.y, maxs.y), std::clamp(blast.z, mins.z, maxs.z) };
    if (blast.DistTo(nearest) > SELF_BLAST_RADIUS)
        return false;

    const Vector center = body.origin + Vector{ 0.0f, 0.0f, height * 0.5f };
    if (std::min(blast.DistTo(body.origin), blast.DistTo(center)) > SELF_BLAST_RADIUS)
        return false;

    Vector push = center - (blast - Vector{ 0.0f, 0.0f, PUSH_Z_BIAS });
    if (push.NormalizeInPlace() < 1.0f || push.z < MIN_PUSH_UP)
        return false;

    trace_t tr;
    Ray_t ray;
    ray.Init(blast, center);
    g_ITrace->TraceRay(ray, MASK_SHOT & ~CONTENTS_HITBOX, &trace::filter_no_player, &tr);
    return tr.fraction >= 1.0f;
}

static std::optional<Plan> solve(const Setup &s, float offset)
{
    const Vector eye = s.fire.origin + s.view_offset;
    int flight       = 3;
    std::optional<Shot> shot;
    Vector angles;

    for (int pass = 0; pass < SOLVE_PASSES; ++pass)
    {
        const Body at_blast = bodyAfter(s, jumpStepFor(s, flight), flight);
        Vector spot         = at_blast.origin;
        if (s.travel)
            spot -= *s.travel * offset;
        angles = aimAt(s, eye, groundBelow(spot, s.ground_z));
        shot   = simulateShot(s, eye, angles);
        if (!shot)
            return std::nullopt;
        if (shot->flight == flight)
            break;
        flight = shot->flight;
    }

    flight              = shot->flight;
    const int jump_step = jumpStepFor(s, flight);
    const int earliest  = std::max(0, flight - s.burst + 1);
    const int latest    = flight + s.burst - 1;
    const bool ctap     = !s.jump_on_fire;
    if (!blastLaunches(shot->blast, bodyAfter(s, jump_step, earliest), ctap) || !blastLaunches(shot->blast, bodyAfter(s, jump_step, latest), ctap))
        return std::nullopt;

    return Plan{ angles, shot->blast, flight, jump_step, std::max(latest, jump_step + 1) + DUCK_HOLD_EXTRA };
}

static std::optional<Plan> solveWithFallback(const Setup &s, float offset)
{
    if (auto plan = solve(s, offset))
        return plan;
    if (s.travel && offset > 0.0f)
        return solve(s, 0.0f);
    return std::nullopt;
}

static Setup setupBeforeMove(bool jump_on_fire)
{
    const int flags = CE_INT(LOCAL_E, netvar.iFlags);
    Setup s{};
    s.fire         = Body{ LOCAL_E->m_vecOrigin(), CE_VECTOR(LOCAL_E, netvar.vVelocity), false, (flags & FL_DUCKING) != 0 };
    s.view_offset  = CE_VECTOR(LOCAL_E, netvar.vViewOffset);
    s.ground_z     = s.fire.origin.z;
    s.jump_on_fire = jump_on_fire;
    s.travel       = travelDirection();
    s.camera_yaw   = g_pLocalPlayer->v_OrigViewangles.y;
    s.side         = fireSide();
    s.burst        = burst();
    float gravity_mod = 0.0f, start_velocity = 0.0f;
    if (!GetProjectileData(LOCAL_W, s.speed, gravity_mod, start_velocity))
        s.speed = 0.0f;
    advance(s.fire, jump_on_fire, jump_on_fire, g_GlobalVars->interval_per_tick, gravity());
    return s;
}

static bool begin()
{
    const float offset = (float) std::max(0, *aim_offset);
    Setup setup{};
    std::optional<Plan> plan;

    if (*mode == MODE_CTAP)
    {
        setup = setupBeforeMove(false);
        if (setup.speed > 0.0f)
            plan = solveWithFallback(setup, offset);
    }
    if (!plan)
    {
        if (last_cmd_jump)
        {
            pending = true;
            current_user_cmd->buttons &= ~IN_JUMP;
            return false;
        }
        setup = setupBeforeMove(true);
        if (setup.speed > 0.0f)
            plan = solveWithFallback(setup, offset);
    }
    if (!plan)
        return false;

    seq          = Sequence{};
    seq.active   = true;
    seq.step     = 0;
    seq.tickbase = CE_INT(LOCAL_E, netvar.nTickBase);
    seq.offset   = offset;
    seq.setup    = setup;
    seq.plan     = *plan;
    seq.weapon   = LOCAL_W;
    rearmed      = false;
    return true;
}

static void driveButtons()
{
    int &buttons = current_user_cmd->buttons;
    if (seq.step == 0)
    {
        buttons |= IN_ATTACK;
        buttons &= ~IN_ATTACK2;
    }
    if (seq.step < seq.plan.jump_step)
        buttons &= ~(IN_JUMP | IN_DUCK);
    else if (seq.step == seq.plan.jump_step)
        buttons |= IN_JUMP | IN_DUCK;
    else
        buttons |= IN_DUCK;
}

static void createMoveBeforePrediction()
{
    if (!current_user_cmd || !current_user_cmd->command_number)
        return;

    const bool user_jump = (current_user_cmd->buttons & IN_JUMP) != 0;
    const bool key_down  = key && key.isKeyDown();
    const bool jump_edge = user_jump && !prev_user_jump;
    const bool key_edge  = key_down && !prev_key;
    prev_user_jump       = user_jump;
    prev_key             = key_down;
    if (*enabled && key)
        hacks::shared::keybinds::Report("Auto rocket jump", key, hacks::shared::keybinds::Mode::Hold, key_down);

    if (!*enabled || !holdingLauncher())
    {
        endSequence();
        pending = false;
        rearmed = true;
        return;
    }

    const int flags     = CE_INT(LOCAL_E, netvar.iFlags);
    const bool grounded = (flags & FL_ONGROUND) != 0;
    if (!grounded)
        rearmed = true;

    if (seq.active)
    {
        ++seq.step;
        if (LOCAL_W != seq.weapon || seq.step > seq.plan.hold_until)
            endSequence();
    }

    if (!seq.active)
    {
        bool wants;
        if (key)
            wants = key_down && (key_edge || rearmed);
        else if (*automatic)
            wants = rearmed;
        else
            wants = jump_edge;
        wants   = wants || pending;
        pending = false;

        if (!wants || !canStart(flags) || !begin())
            return;
    }

    driveButtons();
}

static void createMoveAfterPrediction()
{
    if (!seq.active || seq.step != 0 || !current_user_cmd)
        return;

    const auto cancel = [] {
        current_user_cmd->buttons &= ~IN_ATTACK;
        endSequence();
    };
    if (CE_BAD(LOCAL_E) || CE_BAD(LOCAL_W) || LOCAL_W != seq.weapon)
    {
        cancel();
        return;
    }

    if (CE_INT(LOCAL_E, netvar.nTickBase) != seq.tickbase)
    {
        const int flags     = CE_INT(LOCAL_E, netvar.iFlags);
        const bool airborne = (flags & FL_ONGROUND) == 0;
        if (airborne != seq.setup.jump_on_fire)
        {
            cancel();
            return;
        }
        Setup s       = seq.setup;
        s.fire        = Body{ LOCAL_E->m_vecOrigin(), CE_VECTOR(LOCAL_E, netvar.vVelocity), airborne, (flags & FL_DUCKING) != 0 };
        s.view_offset = CE_VECTOR(LOCAL_E, netvar.vViewOffset);
        auto refined  = solveWithFallback(s, seq.offset);
        if (!refined)
        {
            cancel();
            return;
        }
        seq.setup = s;
        seq.plan  = *refined;
    }

    current_user_cmd->viewangles     = seq.plan.angles;
    g_pLocalPlayer->bUseSilentAngles = true;
}

static void createMoveLate()
{
    if (!current_user_cmd)
        return;
    last_cmd_jump = (current_user_cmd->buttons & IN_JUMP) != 0;
    if (bSendPackets && !*bSendPackets)
    {
        ++choke_run;
        return;
    }
    choke_history[choke_slot] = choke_run;
    choke_slot                = (choke_slot + 1) % CHOKE_HISTORY;
    choke_run                 = 0;
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::CreateMove_NoEnginePred, createMoveBeforePrediction, "autorocketjump", EC::late);
        EC::Register(EC::CreateMove, createMoveAfterPrediction, "autorocketjump_aim", EC::very_early);
        EC::Register(EC::CreateMoveWarp, createMoveAfterPrediction, "autorocketjump_aim_w", EC::very_early);
        EC::Register(EC::CreateMoveLate, createMoveLate, "autorocketjump_late", EC::very_late);
        EC::Register(EC::LevelInit, resetAll, "autorocketjump_levelinit", EC::average);
        EC::Register(EC::LevelShutdown, resetAll, "autorocketjump_shutdown", EC::average);
    });
} // namespace hacks::tf2::autorocketjump
