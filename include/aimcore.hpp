#pragma once

#include <mathlib/vector.h>

class CachedEntity;
class IClientEntity;
struct matrix3x4_t;
struct mstudiobbox_t;

namespace aimcore
{
constexpr int k_max_points    = 24;
constexpr int k_phase_samples = 8;
constexpr int k_pose_boxes    = 64;

enum Penetration : int
{
    penetrate_none            = 0,
    penetrate_my_team         = 11,
    penetrate_all_players     = 12,
    penetrate_nonburning_team = 14,
};

struct Box
{
    const mstudiobbox_t *bbox{ nullptr };
    Vector origin{ 0.0f, 0.0f, 0.0f };
    Vector axis[3]{};
    Vector lo{ 0.0f, 0.0f, 0.0f };
    Vector hi{ 0.0f, 0.0f, 0.0f };
    bool valid{ false };
};

struct Probe
{
    float enter{ 0.0f };
    float exit{ 0.0f };
    float clearance{ 0.0f };
    bool hit{ false };
};

struct Candidate
{
    Vector point{ 0.0f, 0.0f, 0.0f };
    Vector direction{ 0.0f, 0.0f, 0.0f };
    float clearance{ 0.0f };
    float distance{ 0.0f };
};

struct Impact
{
    int hitbox{ -1 };
    float clearance{ 0.0f };
    float enter{ 0.0f };
    bool head{ false };
    bool hit{ false };
};

struct Pose
{
    Box box[k_pose_boxes]{};
    int count{ 0 };
    bool valid{ false };
};

struct Coverage
{
    int covered{ 0 };
    int total{ 0 };
    float clearance{ 0.0f };
    float enter{ 0.0f };
};

struct Bullet
{
    float cone{ 0.0f };
    float error_cone{ 0.0f };
    float range{ 8192.0f };
    float reach{ 8232.0f };
    int bullets{ 1 };
    int penetration{ penetrate_none };
    bool corrected{ false };
    bool perfect{ false };
    bool fixed{ false };
    bool valid{ false };
};

struct Error
{
    float spread{ 0.0f };
    float animation{ 0.0f };
    float position{ 0.0f };
    float user{ 0.0f };
    float required{ 0.0f };
};

struct ErrorTuning
{
    float user{ 0.0f };
    float spread_confidence{ 0.7f };
    float animation_base{ 1.5f };
    float animation_speed{ 2.0f };
    float compensation{ 0.25f };
};

bool resolveBox(CachedEntity *ent, int hitbox, Box &out);
Probe probeBox(const Box &box, const Vector &origin, const Vector &dir);
int latticePoints(const Box &box, int level, Vector out[k_max_points]);
int rankCandidates(const Box &box, const Vector &eye, const Vector &compensation, int level, Candidate out[k_max_points]);
Impact firstImpact(CachedEntity *ent, const Vector &origin, const Vector &dir);

int samplePoses(CachedEntity *ent, Pose out[k_phase_samples]);
Impact firstImpactIn(CachedEntity *ent, const Pose &pose, const Vector &origin, const Vector &dir);
Coverage headCoverage(CachedEntity *ent, const Pose poses[], int count, const Vector &origin, const Vector &dir);

bool surroundBox(CachedEntity *ent, const Vector &origin, Vector &mins, Vector &maxs);
bool crossesSurround(CachedEntity *ent, const Vector &box_origin, const Vector &from, const Vector &dir, float length);

int hitboxIndex(CachedEntity *ent, int semantic);
bool isHeadHitbox(CachedEntity *ent, int index);
bool hitboxShootable(CachedEntity *ent, int index);

Bullet localBullet();
Error errorBudget(CachedEntity *target, float distance, const Bullet &bullet, int stale_ticks, const ErrorTuning &tuning);
float targetSpeed(CachedEntity *ent);

bool shotPathClear(CachedEntity *target, const Vector &from, const Vector &to, const Bullet &bullet);
bool shotLandsOn(CachedEntity *target, const Vector &from, const Vector &dir, const Bullet &bullet);

bool meleeSwingHits(const Vector &angles, IClientEntity *target, Vector *impact);
} // namespace aimcore
