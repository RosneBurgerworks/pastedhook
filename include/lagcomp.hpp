#pragma once

#include <optional>

class CachedEntity;

namespace lagcomp
{
void onRenderStart();
void onNetUpdateEnd();
void levelInit();

float serverLerp();
int lerpTicks();
int staleTicks();
int residualFor(int tick);

bool rewindable(CachedEntity *ent, int tick);
std::optional<int> tickFor(CachedEntity *ent);

bool stamp(int tick);
} // namespace lagcomp
