/*
 * HAimbot.h
 *
 *  Created on: Oct 8, 2016
 *      Author: nullifiedcat
 */

#pragma once

#include "common.hpp"

class ConVar;
class IClientEntity;

namespace hacks::shared::aimbot
{
struct aim_target
{
    CachedEntity *ent{ nullptr };
    Vector aim_position{ 0.0f, 0.0f, 0.0f };
    Vector compensation{ 0.0f, 0.0f, 0.0f };
    Vector launch_view{ 0.0f, 0.0f, 0.0f };
    float fov{ 0.0f };
    float score{ 0.0f };
    float lead{ 0.0f };
    float clearance{ 0.0f };
    float required{ 0.0f };
    float distance{ 0.0f };
    int hitbox{ -1 };
    int coverage{ 0 };
    int coverage_total{ 0 };
    bool has_launch{ false };
    bool visible{ false };
    bool confident{ false };
    bool secured{ false };
    bool valid{ false };
};

extern settings::Boolean engine_projpred;

bool isAiming();
CachedEntity *CurrentTarget();
} // namespace hacks::shared::aimbot
