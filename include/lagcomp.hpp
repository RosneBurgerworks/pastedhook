#pragma once

#include <optional>

class CachedEntity;

namespace lagcomp
{
void onRenderStart();
void onCreateMove();
void levelInit();

int lerpTicks();
int windowTicks();
int renderTick();
unsigned renderCount();
int staleTicks();
int residualFor(int tick);

std::optional<int> tickFor(CachedEntity *ent);
std::optional<int> tickForSimTime(float simtime);

bool stamp(int tick);
bool stamped();
int stampedTick();
int residualTicks();
float residualTime();
} // namespace lagcomp
