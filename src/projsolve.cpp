#include "common.hpp"
#include "projsolve.hpp"
#include "movesim.hpp"

#include <cmath>

namespace projsolve
{
static constexpr float kPipeLaunchScale = 0.9f;
static constexpr int kMaxIters          = 6;
static constexpr float kMinHoriz        = 1.0f;
static constexpr float kMaxSimTime      = 3.0f;
static constexpr float kDefaultInterval = 0.015f;

static ConVar *sv_gravity = nullptr;

class FilterProjectile : public trace::FilterDefault
{
public:
    IClientEntity *target = nullptr;
    bool hit_teammates    = false;

    bool ShouldHitEntity(IHandleEntity *handle, int mask) override
    {
        if (!handle)
            return false;
        auto *entity = (IClientEntity *) handle;
        if (target && entity == target)
            return true;
        if (hit_teammates)
        {
            if (entity == m_pSelf)
                return false;
            ClientClass *clazz = EntClientClass(entity);
            if (!clazz)
                return false;
            if (class_is(clazz->m_ClassID, CL_CLASS(CFuncRespawnRoomVisualizer), CL_CLASS(CFuncAreaPortalWindow)))
                return false;
            return true;
        }
        return trace::FilterDefault::ShouldHitEntity(handle, mask);
    }
};

static FilterProjectile filter_projectile;

static bool segmentHit(const Model &model, const Vector &from, const Vector &to, CachedEntity *target, bool allow_miss, trace_t *out)
{
    trace_t local{};
    trace_t *tr = out ? out : &local;
    *tr         = trace_t{};
    if (CE_BAD(target))
        return false;

    Ray_t ray;
    const Vector hull(model.hull, model.hull, model.hull);
    ray.Init(from, to, -hull, hull);
    if (CE_GOOD(LOCAL_E))
        filter_projectile.SetSelf(RAW_ENT(LOCAL_E));
    filter_projectile.target        = RAW_ENT(target);
    filter_projectile.hit_teammates = model.hit_teammates;
    g_ITrace->TraceRay(ray, MASK_SHOT_HULL, &filter_projectile, tr);

    if ((IClientEntity *) tr->m_pEnt == RAW_ENT(target))
        return true;
    return allow_miss ? !tr->DidHit() : false;
}

static float worldGravity()
{
    if (!sv_gravity && g_ICvar)
        sv_gravity = g_ICvar->FindVar("sv_gravity");
    return sv_gravity ? sv_gravity->GetFloat() : 800.0f;
}

static float tickInterval()
{
    const float iv = g_GlobalVars ? g_GlobalVars->interval_per_tick : 0.0f;
    return iv > 0.0f ? iv : kDefaultInterval;
}

static bool finiteVec(const Vector &v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

static float hullForWeapon(int id)
{
    if (class_is(id, CL_CLASS(CTFRocketLauncher), CL_CLASS(CTFRocketLauncher_Mortar), CL_CLASS(CTFRocketLauncher_AirStrike), CL_CLASS(CTFRocketLauncher_DirectHit), CL_CLASS(CTFPipebombLauncher), CL_CLASS(CTFGrenadeLauncher), CL_CLASS(CTFCannon)))
        return 4.0f;
    if (class_is(id, CL_CLASS(CTFFlareGun), CL_CLASS(CTFFlareGun_Revenge), CL_CLASS(CTFDRGPomson)))
        return 2.0f;
    if (class_is(id, CL_CLASS(CTFSyringeGun), CL_CLASS(CTFCompoundBow)))
        return 1.0f;
    return 3.0f;
}

bool modelFor(CachedEntity *weapon, Model &out)
{
    out = Model{};
    if (CE_BAD(weapon))
        return false;
    float speed = 0.0f, gravity = 0.0f, up_velocity = 0.0f;
    if (!GetProjectileData(weapon, speed, gravity, up_velocity) || speed <= 0.0f || !std::isfinite(speed))
        return false;

    out.speed       = speed;
    out.gravity     = gravity;
    out.up_velocity = up_velocity;
    out.kind        = up_velocity > 0.0f ? launch_kind::pipe : launch_kind::fire_setup;
    out.hull        = hullForWeapon(weapon->m_iClassID());
    out.hit_teammates = class_is(weapon->m_iClassID(), CL_CLASS(CTFCrossbow), CL_CLASS(CTFShotgunBuildingRescue));
    out.hitbox_aim  = out.kind == launch_kind::fire_setup && gravity < 0.01f;
    out.valid       = true;
    return true;
}

void applyOverrides(Model &model, float speed, float gravity, float up_velocity)
{
    if (speed > 0.0f)
        model.speed = speed;
    if (gravity > 0.0f)
        model.gravity = gravity;
    if (up_velocity > 0.0f)
        model.up_velocity = up_velocity;
    model.kind = model.up_velocity > 0.0f ? launch_kind::pipe : launch_kind::fire_setup;
}

float latencyDelay()
{
    float latency = 0.0f;
    if (g_IEngine)
    {
        auto *nc = g_IEngine->GetNetChannelInfo();
        if (nc)
            latency = nc->GetLatency(FLOW_OUTGOING);
    }
    return latency + ClientInterpAmount();
}

float serverTime()
{
    return g_GlobalVars ? g_GlobalVars->curtime : 0.0f;
}

static void launchFrame(const Model &model, float &out_speed, float &out_bias)
{
    if (model.kind == launch_kind::pipe)
    {
        out_speed = kPipeLaunchScale * std::sqrt(model.speed * model.speed + model.up_velocity * model.up_velocity);
        out_bias  = std::atan2(model.up_velocity, model.speed);
    }
    else
    {
        out_speed = model.speed;
        out_bias  = 0.0f;
    }
}

static bool solveElevation(const Model &model, const Vector &from, const Vector &point, float &out_elev, float &out_time)
{
    Vector flat = point - from;
    const float h = flat.z;
    flat.z        = 0.0f;
    const float d = flat.Length();
    if (d < kMinHoriz)
        return false;

    float launch_speed, bias;
    launchFrame(model, launch_speed, bias);
    if (launch_speed <= 0.0f)
        return false;

    const float g = model.gravity * worldGravity();
    if (g <= 0.01f)
    {
        out_elev = std::atan2(h, d) - bias;
        out_time = std::sqrt(d * d + h * h) / launch_speed;
        return std::isfinite(out_elev) && std::isfinite(out_time);
    }

    const float s2   = launch_speed * launch_speed;
    const float disc = s2 * s2 - g * (g * d * d + 2.0f * h * s2);
    if (disc < 0.0f)
        return false;

    const float beta = std::atan((s2 - std::sqrt(disc)) / (g * d));
    out_elev         = beta - bias;
    const float cosb = std::cos(beta);
    if (std::fabs(cosb) < 1e-4f)
        return false;
    out_time = d / (launch_speed * cosb);
    return std::isfinite(out_elev) && std::isfinite(out_time) && out_time > 0.0f;
}

bool flightTime(const Model &model, const Vector &src, const Vector &point, float &time)
{
    float elev;
    return solveElevation(model, src, point, elev, time);
}

Vector approxSource(const Model &model, const Vector &point)
{
    const Vector eye = g_pLocalPlayer->v_Eye;
    return getShootPos(GetAimAtAngles(eye, point));
}

static bool viewFor(const Model &model, const Vector &from, const Vector &point, Vector &view, float &time)
{
    float elev;
    if (!solveElevation(model, from, point, elev, time))
        return false;
    Vector flat = point - from;
    flat.z      = 0.0f;
    view.Init(-RAD2DEG(elev), RAD2DEG(std::atan2(flat.y, flat.x)), 0.0f);
    if (view.x > 89.0f)
        view.x = 89.0f;
    else if (view.x < -89.0f)
        view.x = -89.0f;
    return true;
}

bool aimAt(const Model &model, const Vector &point, const TargetBox &box, Launch &out)
{
    (void) box;
    const Vector eye = g_pLocalPlayer->v_Eye;
    if (!finiteVec(point))
        return false;

    Vector view;
    float time;
    if (!viewFor(model, eye, point, view, time))
        return false;

    const Vector src = getShootPos(view);
    if (finiteVec(src) && src.DistToSqr(eye) > 1.0f)
    {
        Vector refined;
        float refined_time;
        if (viewFor(model, src, point, refined, refined_time))
        {
            view = refined;
            time = refined_time;
        }
    }

    Vector forward, right, up;
    AngleVectors3(VectorToQAngle(view), &forward, &right, &up);

    out.view     = view;
    out.src      = src;
    out.velocity = model.kind == launch_kind::pipe ? (forward * model.speed + up * model.up_velocity) * kPipeLaunchScale : forward * model.speed;
    out.flight   = time;
    return true;
}

bool pathClear(const Model &model, const Launch &launch, const Vector &point, float tolerance, IClientEntity *target, std::vector<Vector> *trail)
{
    CachedEntity *ce = nullptr;
    if (target)
    {
        const int idx = EntIndex(target);
        if (IDX_GOOD(idx))
            ce = ENTITY(idx);
    }
    if (CE_BAD(ce))
        return false;

    const float g = model.gravity * worldGravity();
    if (g <= 0.01f)
    {
        if (trail)
        {
            trail->push_back(launch.src);
            trail->push_back(point);
        }
        return segmentHit(model, launch.src, point, ce, false, nullptr);
    }

    const float dt = tickInterval();
    auto at        = [&](float t)
    {
        Vector cur = launch.src + launch.velocity * t;
        cur.z      = launch.src.z + launch.velocity.z * t - 0.5f * g * t * t;
        return cur;
    };

    Vector last = launch.src;
    if (trail)
        trail->push_back(last);
    for (float t = dt; t < launch.flight + dt; t = std::min(t + dt, launch.flight))
    {
        const Vector cur = at(t);
        trace_t tr{};
        const bool clear = segmentHit(model, last, cur, ce, true, &tr);
        if (trail)
            trail->push_back(cur);
        if ((IClientEntity *) tr.m_pEnt == target)
            return true;
        if (!clear)
            return false;
        last = cur;
        if (t >= launch.flight)
            break;
    }
    return at(launch.flight).DistTo(point) <= tolerance + model.hull;
}

static int simulateTarget(CachedEntity *target, int strafe, float max_time, std::vector<Vector> &path)
{
    movesim::World world{};
    if (!movesim::loadWorld(world))
        return 0;
    movesim::Body body{};
    if (!movesim::initBody(target, strafe, body))
        return 0;

    const float interval = world.interval > 0.0f ? world.interval : tickInterval();
    const int steps      = std::clamp((int) std::ceil(max_time / interval), 1, 512);

    path.clear();
    path.reserve(steps + 1);
    path.push_back(body.origin);
    for (int i = 0; i < steps; ++i)
    {
        movesim::step(world, body);
        if (!finiteVec(body.origin))
            break;
        path.push_back(body.origin);
    }
    return (int) path.size();
}

bool solveMoving(const Model &model, CachedEntity *target, const std::vector<AimPoint> &points, float delay, float max_time, int strafe, bool want_trail, Solution &out)
{
    out = Solution{};
    if (!model.valid || CE_BAD(target) || points.empty())
        return false;

    const float clamped_time = std::clamp(max_time, 0.1f, kMaxSimTime);
    std::vector<Vector> path;
    const int count = simulateTarget(target, strafe, clamped_time + delay, path);
    if (count <= 0)
        return false;

    const float interval = tickInterval();
    IClientEntity *raw    = RAW_ENT(target);
    const Vector eye      = g_pLocalPlayer->v_Eye;

    TargetBox box{};
    box.ent   = raw;
    box.valid = true;

    bool have_best    = false;
    float best_flight = FLT_MAX;
    Launch best_launch{};
    Vector best_point{};
    int best_idx = 0;
    std::vector<Vector> best_trail;

    for (const auto &ap : points)
    {
        float flight = eye.DistTo(path[0] + ap.offset) / std::max(1.0f, model.speed);
        Launch launch{};
        Vector point{};
        int idx     = 0;
        bool solved = false;
        for (int iter = 0; iter < kMaxIters; ++iter)
        {
            const float total = delay + flight;
            idx               = (int) std::lround(total / interval);
            if (idx < 0 || idx >= count)
                break;
            point = path[idx] + ap.offset;
            if (!aimAt(model, point, box, launch))
                break;
            const float next = launch.flight;
            if (std::fabs(next - flight) < interval * 0.5f)
            {
                flight = next;
                solved = true;
                break;
            }
            flight = next;
        }
        if (!solved || !(flight > 0.0f) || flight > clamped_time)
            continue;
        if (have_best && flight >= best_flight)
            continue;

        std::vector<Vector> trail;
        if (!pathClear(model, launch, point, ap.tolerance, raw, want_trail ? &trail : nullptr))
            continue;

        have_best   = true;
        best_flight = flight;
        best_launch = launch;
        best_point  = point;
        best_idx    = idx;
        if (want_trail)
            best_trail = std::move(trail);
    }

    if (!have_best)
        return false;

    out.launch      = best_launch;
    out.point       = best_point;
    out.lead        = best_flight;
    out.point_index = best_idx;
    if (want_trail)
    {
        out.projectile_path = std::move(best_trail);
        out.target_path.assign(path.begin(), path.begin() + std::min(best_idx + 1, count));
    }
    return true;
}

bool solveStatic(const Model &model, CachedEntity *target, const Vector &point, const Vector &velocity, float delay, float tolerance, bool want_trail, Solution &out)
{
    out = Solution{};
    if (!model.valid || CE_BAD(target) || !finiteVec(point))
        return false;

    IClientEntity *raw = RAW_ENT(target);
    const Vector eye   = g_pLocalPlayer->v_Eye;
    const bool moving  = !velocity.IsZero(0.1f) && finiteVec(velocity);

    float flight = eye.DistTo(point) / std::max(1.0f, model.speed);
    Launch launch{};
    Vector aim = point;
    bool solved = false;
    for (int iter = 0; iter < kMaxIters; ++iter)
    {
        aim = moving ? point + velocity * (delay + flight) : point;
        if (!aimAt(model, aim, { raw, {}, {}, true }, launch))
            break;
        const float next = launch.flight;
        if (std::fabs(next - flight) < tickInterval() * 0.5f)
        {
            flight = next;
            solved = true;
            break;
        }
        flight = next;
    }
    if (!solved)
        return false;

    std::vector<Vector> trail;
    if (!pathClear(model, launch, aim, tolerance, raw, want_trail ? &trail : nullptr))
        return false;

    out.launch = launch;
    out.point  = aim;
    out.lead   = flight;
    if (want_trail)
        out.projectile_path = std::move(trail);
    return true;
}
} // namespace projsolve
