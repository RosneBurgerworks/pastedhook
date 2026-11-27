#pragma once

namespace hacks::shared::silent_nonbullet
{
// bAttackLastTick is primary-button history from the previous command, not engine-tick history.
// EC::average cannot see the aimbot's EC::late writes. Run at EC::very_late, before UpdateEnd().
void CreateMove();
void Reset();
void InitRoutine();
} // namespace hacks::shared::silent_nonbullet
