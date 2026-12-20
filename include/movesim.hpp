#pragma once

#include <mathlib/vector.h>

class CachedEntity;

namespace movesim
{
struct World
{
    float gravity{ 0.0f };
    float friction{ 0.0f };
    float stop_speed{ 0.0f };
    float accelerate{ 0.0f };
    float step_size{ 0.0f };
    float interval{ 0.0f };
};

struct Body
{
    Vector origin{ 0.0f, 0.0f, 0.0f };
    Vector velocity{ 0.0f, 0.0f, 0.0f };
    Vector mins{ 0.0f, 0.0f, 0.0f };
    Vector maxs{ 0.0f, 0.0f, 0.0f };
    float max_speed{ 0.0f };
    float wish_speed{ 0.0f };
    float gravity_scale{ 1.0f };
    float yaw_rate{ 0.0f };
    bool on_ground{ false };
    bool strafe_ground{ false };
    bool strafe_air{ false };
    bool collide{ true };
};

enum strafe_mode
{
    strafe_off    = 0,
    strafe_air    = 1,
    strafe_always = 2
};

bool loadWorld(World &out);
bool initBody(CachedEntity *ent, int strafe, Body &out);
void step(const World &world, Body &body);
float yawRate(int ent_idx);
void record();
void reset();
} // namespace movesim
