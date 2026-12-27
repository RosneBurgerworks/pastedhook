#pragma once

#include "sdk.hpp"

namespace setupbones_reconst
{
bool SetupBones(IClientEntity *ent, matrix3x4_t *pBoneToWorld, int boneMask, float time);
bool SetupBonesAtCycle(IClientEntity *ent, matrix3x4_t *pBoneToWorld, int boneMask, float time, float cycle);
float MainCycle(IClientEntity *ent);
Vector BuildOrigin(IClientEntity *ent);
}
