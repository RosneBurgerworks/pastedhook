#pragma once

#include <mathlib/vector.h>
#include <vector>

class CachedEntity;
class IClientEntity;

namespace projsolve
{
enum class launch_kind
{
    fire_setup,
    pipe
};

struct Model
{
    launch_kind kind{ launch_kind::fire_setup };
    Vector offset{ 0.0f, 0.0f, 0.0f };
    float speed{ 0.0f };
    float gravity{ 0.0f };
    float up_velocity{ 0.0f };
    float hull{ 0.0f };
    bool hit_teammates{ false };
    bool spawn_trace{ false };
    bool feet_ok{ false };
    bool hitbox_aim{ false };
    bool valid{ false };
};

struct Launch
{
    Vector view{ 0.0f, 0.0f, 0.0f };
    Vector src{ 0.0f, 0.0f, 0.0f };
    Vector velocity{ 0.0f, 0.0f, 0.0f };
    float flight{ 0.0f };
};

struct TargetBox
{
    IClientEntity *ent{ nullptr };
    Vector mins{ 0.0f, 0.0f, 0.0f };
    Vector maxs{ 0.0f, 0.0f, 0.0f };
    bool valid{ false };
};

struct AimPoint
{
    Vector offset{ 0.0f, 0.0f, 0.0f };
    bool ground_only{ false };
    float tolerance{ 0.0f };
};

struct Solution
{
    Launch launch{};
    Vector point{ 0.0f, 0.0f, 0.0f };
    float lead{ 0.0f };
    int point_index{ -1 };
    std::vector<Vector> target_path{};
    std::vector<Vector> projectile_path{};
};

bool modelFor(CachedEntity *weapon, Model &out);
void applyOverrides(Model &model, float speed, float gravity, float up_velocity);
float latencyDelay();
float serverTime();

bool flightTime(const Model &model, const Vector &src, const Vector &point, float &time);
Vector approxSource(const Model &model, const Vector &point);
bool aimAt(const Model &model, const Vector &point, const TargetBox &box, Launch &out);
bool pathClear(const Model &model, const Launch &launch, const Vector &point, float tolerance, IClientEntity *target, std::vector<Vector> *trail);

bool solveMoving(const Model &model, CachedEntity *target, const std::vector<AimPoint> &points, float delay, float max_time, int strafe, bool want_trail, Solution &out);
bool solveStatic(const Model &model, CachedEntity *target, const Vector &point, const Vector &velocity, float delay, float tolerance, bool want_trail, Solution &out);
} // namespace projsolve
