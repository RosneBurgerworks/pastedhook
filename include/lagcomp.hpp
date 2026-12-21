#pragma once

#include <optional>

class CachedEntity;

namespace lagcomp
{
void onRenderStart();
void levelInit();

int lerpTicks();
int staleTicks();
int residualFor(int tick);

std::optional<int> tickFor(CachedEntity *ent);

bool stamp(int tick);
} // namespace lagcomp
