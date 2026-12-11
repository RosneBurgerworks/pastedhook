#pragma once

#include <optional>

class CachedEntity;

namespace lagcomp
{
void onRenderStart();
std::optional<int> tickFor(CachedEntity *ent);
void levelInit();
} // namespace lagcomp
