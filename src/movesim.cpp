#include "common.hpp"
#include "movesim.hpp"

#include <array>
#include <cmath>

namespace movesim
{
static constexpr int HISTORY_SIZE         = 12;
static constexpr int MIN_YAW_SAMPLES      = 3;
static constexpr int MAX_YAW_PAIRS        = 6;
static constexpr int MAX_SAMPLE_GAP_TICKS = 8;
static constexpr float MIN_STRAFE_SPEED   = 50.0f;
static constexpr float MAX_YAW_STEP       = 45.0f;
static constexpr float GROUND_NORMAL_Z    = 0.7f;
static constexpr float NON_JUMP_VELOCITY  = 140.0f;
static constexpr float GROUND_PROBE       = 2.0f;
static constexpr int MAX_BUMPS            = 4;
static constexpr float MAX_PLAUSIBLE_VEL  = 4000.0f;
static constexpr float MAX_PLAUSIBLE_COORD = 65536.0f;
static constexpr int UNSTICK_STEPS        = 4;

struct sample
{
    float simtime{ 0.0f };
    float yaw{ 0.0f };
    float speed{ 0.0f };
};

struct history
{
    std::array<sample, HISTORY_SIZE> ring{};
    int count{ 0 };
    int head{ 0 };
    float last_simtime{ -1.0f };

    void clear()
    {
        count        = 0;
        head         = 0;
        last_simtime = -1.0f;
    }
    void push(const sample &s)
    {
        head       = (head + 1) % HISTORY_SIZE;
        ring[head] = s;
        count      = std::min(count + 1, HISTORY_SIZE);
    }
    const sample &newest(int k) const
    {
        return ring[(head - k + HISTORY_SIZE * 2) % HISTORY_SIZE];
    }
};

static std::array<history, PLAYER_ARRAY_SIZE> histories{};

static bool finiteVec(const Vector &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

static float normalizeYaw(float yaw)
{
    yaw = std::fmod(yaw + 180.0f, 360.0f);
    if (yaw < 0.0f)
        yaw += 360.0f;
    return yaw - 180.0f;
}

static ConVar *findVar(ConVar *&slot, const char *name)
{
    if (!slot && g_ICvar)
        slot = g_ICvar->FindVar(name);
    return slot;
}

bool loadWorld(World &out)
{
    static ConVar *gravity    = nullptr;
    static ConVar *friction   = nullptr;
    static ConVar *stopspeed  = nullptr;
    static ConVar *accelerate = nullptr;
    static ConVar *stepsize   = nullptr;
    if (!findVar(gravity, "sv_gravity") || !findVar(friction, "sv_friction") || !findVar(stopspeed, "sv_stopspeed") || !findVar(accelerate, "sv_accelerate"))
        return false;
    findVar(stepsize, "sv_stepsize");
    out.gravity    = gravity->GetFloat();
    out.friction   = friction->GetFloat();
    out.stop_speed = stopspeed->GetFloat();
    out.accelerate = accelerate->GetFloat();
    out.step_size  = stepsize ? stepsize->GetFloat() : 0.0f;
    out.interval   = g_GlobalVars ? g_GlobalVars->interval_per_tick : 0.0f;
    if (!std::isfinite(out.gravity) || !std::isfinite(out.friction) || !std::isfinite(out.stop_speed) || !std::isfinite(out.accelerate) || !std::isfinite(out.step_size))
        return false;
    if (out.gravity < 0.0f || out.friction < 0.0f || out.stop_speed < 0.0f || out.accelerate < 0.0f || out.step_size < 0.0f)
        return false;
    return out.interval > 0.0f && out.interval < 0.1f;
}

static void traceHull(const Body &b, const Vector &start, const Vector &end, trace_t &tr)
{
    Ray_t ray;
    ray.Init(start, end, b.mins, b.maxs);
    if (CE_GOOD(LOCAL_E))
        trace::filter_no_player.SetSelf(RAW_ENT(LOCAL_E));
    g_ITrace->TraceRay(ray, MASK_PLAYERSOLID, &trace::filter_no_player, &tr);
}

static bool probeGround(Body &b)
{
    if (b.velocity.z > NON_JUMP_VELOCITY)
        return false;
    trace_t tr;
    traceHull(b, b.origin, b.origin - Vector(0.0f, 0.0f, GROUND_PROBE), tr);
    if (tr.startsolid || tr.fraction >= 1.0f || tr.plane.normal.z < GROUND_NORMAL_Z)
        return false;
    b.origin = tr.endpos;
    return true;
}

static void tryMove(Body &b, float dt)
{
    const Vector original = b.velocity;
    Vector planes[MAX_BUMPS];
    int plane_count = 0;
    float time_left = dt;
    for (int bump = 0; bump < MAX_BUMPS && time_left > 0.0f; ++bump)
    {
        if (b.velocity.LengthSqr() < 1e-6f)
            break;
        trace_t tr;
        traceHull(b, b.origin, b.origin + b.velocity * time_left, tr);
        if (tr.allsolid)
        {
            b.velocity.Init();
            return;
        }
        if (tr.fraction > 0.0f)
            b.origin = tr.endpos;
        if (tr.fraction >= 1.0f)
            break;
        time_left -= time_left * tr.fraction;

        const Vector normal = tr.plane.normal;
        b.velocity -= normal * b.velocity.Dot(normal);
        planes[plane_count++] = normal;

        for (int i = 0; i + 1 < plane_count; ++i)
        {
            if (b.velocity.Dot(planes[i]) >= 0.0f)
                continue;
            Vector crease = planes[i].Cross(normal);
            if (crease.NormalizeInPlace() < 1e-4f)
            {
                b.velocity.Init();
                return;
            }
            b.velocity = crease * crease.Dot(b.velocity);
            break;
        }
        if (b.velocity.Dot(original) <= 0.0f)
        {
            b.velocity.Init();
            return;
        }
    }
}

static void stepMove(const World &w, Body &b, float dt)
{
    const Vector start_pos = b.origin;
    const Vector start_vel = b.velocity;

    tryMove(b, dt);
    const Vector down_pos = b.origin;
    const Vector down_vel = b.velocity;

    if (w.step_size <= 0.0f)
        return;

    Body up = b;
    up.origin   = start_pos;
    up.velocity = start_vel;
    trace_t tr;
    traceHull(up, up.origin, up.origin + Vector(0.0f, 0.0f, w.step_size), tr);
    if (tr.startsolid || tr.allsolid)
        return;
    up.origin = tr.endpos;
    tryMove(up, dt);
    traceHull(up, up.origin, up.origin - Vector(0.0f, 0.0f, w.step_size), tr);
    if (tr.startsolid || tr.allsolid || tr.fraction >= 1.0f || tr.plane.normal.z < GROUND_NORMAL_Z)
        return;
    up.origin = tr.endpos;

    const float down_dist = (down_pos - start_pos).Length2DSqr();
    const float up_dist   = (up.origin - start_pos).Length2DSqr();
    if (up_dist > down_dist)
    {
        b.origin     = up.origin;
        b.velocity   = up.velocity;
        b.velocity.z = down_vel.z;
    }
}

static void stayOnGround(const World &w, Body &b)
{
    if (w.step_size <= 0.0f)
        return;
    trace_t tr;
    traceHull(b, b.origin + Vector(0.0f, 0.0f, GROUND_PROBE), b.origin, tr);
    if (tr.startsolid)
        return;
    const Vector start = tr.endpos;
    traceHull(b, start, start - Vector(0.0f, 0.0f, w.step_size), tr);
    if (tr.startsolid || tr.allsolid || tr.fraction <= 0.0f || tr.fraction >= 1.0f || tr.plane.normal.z < GROUND_NORMAL_Z)
        return;
    b.origin = tr.endpos;
}

static Vector rotateYaw(const Vector &v, float degrees)
{
    if (degrees == 0.0f)
        return v;
    float s, c;
    SinCos(DEG2RAD(degrees), &s, &c);
    return Vector(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
}

static void friction(const World &w, Body &b, float dt)
{
    const float speed = b.velocity.Length();
    if (speed < 0.1f)
        return;
    const float control = speed < w.stop_speed ? w.stop_speed : speed;
    const float drop    = control * w.friction * dt;
    const float scale   = std::max(speed - drop, 0.0f) / speed;
    b.velocity *= scale;
}

static void accelerate(const World &w, Body &b, const Vector &wishdir, float wishspeed, float dt)
{
    const float current = b.velocity.Dot(wishdir);
    const float add     = wishspeed - current;
    if (add <= 0.0f)
        return;
    const float accel = std::min(w.accelerate * dt * wishspeed, add);
    b.velocity += wishdir * accel;
}

static void groundMove(const World &w, Body &b, float dt)
{
    b.velocity.z = 0.0f;
    Vector wishdir(b.velocity.x, b.velocity.y, 0.0f);
    const float speed2d = wishdir.NormalizeInPlace();
    if (b.strafe_ground)
        wishdir = rotateYaw(wishdir, b.yaw_rate);

    friction(w, b, dt);
    if (speed2d > 1.0f && b.wish_speed > 0.0f)
        accelerate(w, b, wishdir, b.wish_speed, dt);

    if (b.velocity.Length2DSqr() < 1e-4f)
    {
        b.velocity.Init();
        return;
    }

    trace_t tr;
    const Vector dest = b.origin + b.velocity * dt;
    traceHull(b, b.origin, dest, tr);
    if (!tr.startsolid && tr.fraction >= 1.0f)
    {
        b.origin = dest;
        stayOnGround(w, b);
        return;
    }
    stepMove(w, b, dt);
    stayOnGround(w, b);
}

static void airMove(const World &w, Body &b, float dt)
{
    if (b.strafe_air)
        b.velocity = rotateYaw(b.velocity, b.yaw_rate);
    const float g = w.gravity * b.gravity_scale * dt * 0.5f;
    b.velocity.z -= g;
    tryMove(b, dt);
    b.velocity.z -= g;
}

void step(const World &w, Body &b)
{
    const float dt = w.interval;
    if (!b.collide)
    {
        if (!b.on_ground)
        {
            const float g = w.gravity * b.gravity_scale * dt * 0.5f;
            b.velocity.z -= g;
            b.origin += b.velocity * dt;
            b.velocity.z -= g;
        }
        else
            b.origin += b.velocity * dt;
        return;
    }

    if (b.on_ground)
        groundMove(w, b, dt);
    else
        airMove(w, b, dt);

    const bool was_ground = b.on_ground;
    b.on_ground           = probeGround(b);
    if (b.on_ground && !was_ground)
        b.velocity.z = 0.0f;
}

float yawRate(int ent_idx)
{
    if (ent_idx <= 0 || ent_idx >= PLAYER_ARRAY_SIZE || !g_GlobalVars)
        return 0.0f;
    const history &h     = histories[ent_idx];
    const float interval = g_GlobalVars->interval_per_tick;
    if (h.count < MIN_YAW_SAMPLES + 1 || !(interval > 0.0f))
        return 0.0f;

    float sum    = 0.0f;
    int used     = 0;
    int positive = 0;
    int negative = 0;
    const int pairs = std::min(h.count - 1, MAX_YAW_PAIRS);
    for (int k = 0; k < pairs; ++k)
    {
        const sample &newer = h.newest(k);
        const sample &older = h.newest(k + 1);
        if (newer.speed < MIN_STRAFE_SPEED || older.speed < MIN_STRAFE_SPEED)
            break;
        const int ticks = (int) std::lround((newer.simtime - older.simtime) / interval);
        if (ticks < 1)
            continue;
        if (ticks > MAX_SAMPLE_GAP_TICKS)
            break;
        const float rate = normalizeYaw(newer.yaw - older.yaw) / float(ticks);
        if (std::fabs(rate) > MAX_YAW_STEP)
            return 0.0f;
        sum += rate;
        ++used;
        if (rate > 0.0f)
            ++positive;
        else if (rate < 0.0f)
            ++negative;
    }
    if (used < MIN_YAW_SAMPLES || (positive && negative))
        return 0.0f;
    return sum / float(used);
}

bool initBody(CachedEntity *ent, int strafe, Body &out)
{
    if (CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER)
        return false;
    IClientEntity *raw = RAW_ENT(ent);
    out                = Body{};
    out.origin         = re::C_BaseEntity::GetAbsOrigin(raw);
    if (!finiteVec(out.origin) || std::fabs(out.origin.x) > MAX_PLAUSIBLE_COORD || std::fabs(out.origin.y) > MAX_PLAUSIBLE_COORD || std::fabs(out.origin.z) > MAX_PLAUSIBLE_COORD)
        return false;

    Vector velocity{ 0.0f, 0.0f, 0.0f };
    if (velocity::EstimateAbsVelocity)
        velocity::EstimateAbsVelocity(raw, velocity);
    if (!finiteVec(velocity) || velocity.Length() > MAX_PLAUSIBLE_VEL)
        velocity.Init();
    out.velocity = velocity;

    out.mins = EntOBBMins(raw);
    out.maxs = EntOBBMaxs(raw);
    if (!finiteVec(out.mins) || !finiteVec(out.maxs) || out.maxs.x <= out.mins.x || out.maxs.y <= out.mins.y || out.maxs.z <= out.mins.z)
        return false;

    const float speed2d = velocity.Length2D();
    float max_speed     = CE_FLOAT(ent, netvar.m_flMaxspeed);
    if (!std::isfinite(max_speed) || max_speed <= 1.0f || max_speed > 1000.0f)
        max_speed = speed2d;
    out.max_speed     = max_speed;
    out.wish_speed    = std::min(speed2d, max_speed);
    out.gravity_scale = PlayerGravityMod(ent);
    out.on_ground     = (CE_INT(ent, netvar.iFlags) & FL_ONGROUND) != 0;
    out.strafe_air    = strafe >= strafe_air;
    out.strafe_ground = strafe >= strafe_always;
    out.yaw_rate      = strafe != strafe_off ? yawRate(ent->m_IDX) : 0.0f;
    if (out.on_ground)
        out.velocity.z = 0.0f;

    trace_t tr;
    out.collide = false;
    for (int lift = 0; lift < UNSTICK_STEPS; ++lift)
    {
        const Vector probe = out.origin + Vector(0.0f, 0.0f, float(lift));
        traceHull(out, probe, probe, tr);
        if (!tr.startsolid && !tr.allsolid)
        {
            out.origin  = probe;
            out.collide = true;
            break;
        }
    }
    return true;
}

void record()
{
    if (!g_IEngine || !g_GlobalVars)
        return;
    const int max_idx = std::min(g_IEngine->GetMaxClients(), PLAYER_ARRAY_SIZE - 1);
    for (int i = 1; i <= max_idx; ++i)
    {
        history &h        = histories[i];
        CachedEntity *ent = ENTITY(i);
        if (CE_BAD(ent) || ent->m_Type() != ENTITY_PLAYER || !ent->m_bAlivePlayer() || ent == LOCAL_E)
        {
            h.clear();
            continue;
        }
        const float simtime = CE_FLOAT(ent, netvar.m_flSimulationTime);
        if (!(simtime > 0.0f) || !std::isfinite(simtime) || simtime == h.last_simtime)
            continue;
        if (h.last_simtime > 0.0f && simtime < h.last_simtime)
            h.clear();

        Vector velocity{ 0.0f, 0.0f, 0.0f };
        if (velocity::EstimateAbsVelocity)
            velocity::EstimateAbsVelocity(RAW_ENT(ent), velocity);
        if (!finiteVec(velocity))
            continue;
        sample s;
        s.simtime = simtime;
        s.speed   = velocity.Length2D();
        s.yaw     = s.speed > 0.0f ? RAD2DEG(std::atan2(velocity.y, velocity.x)) : 0.0f;
        h.push(s);
        h.last_simtime = simtime;
    }
}

void reset()
{
    for (auto &h : histories)
        h.clear();
}

static InitRoutine init(
    []()
    {
        EC::Register(EC::CreateMove, record, "cm_movesim_record", EC::very_early);
        EC::Register(EC::LevelInit, reset, "init_movesim", EC::average);
        EC::Register(EC::LevelShutdown, reset, "shutdown_movesim", EC::average);
    });
} // namespace movesim
