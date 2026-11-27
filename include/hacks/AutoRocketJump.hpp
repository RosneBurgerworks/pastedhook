#pragma once

namespace hacks::tf2::autorocketjump
{
// True while a jump is being executed, so anything that rewrites view angles
// (anti-aim in particular) can stay out of the way until the rocket is away.
bool isRunning();
} // namespace hacks::tf2::autorocketjump
