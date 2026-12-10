/*
 * PSilent.hpp
 *
 *  Created on: Dec 10, 2026
 *      Author: HappyKuro
 */

#pragma once

namespace hacks::tf2::psilent
{
// Asked by the CL_Move detour in Tickbase.cpp, once per engine frame, before
// the engine builds the command: true means "choke this command", which is what
// makes the aim command leave in the same datagram as the real-angle command
// after it. Latches the arm flag that createMove() consumes.
bool WantChoke();

// Runs at EC::very_late, after the aimbot has had its say.
void CreateMove();

// Target tracking and the reaction window, dropped on death and map change.
void Reset();

void InitRoutine();
} // namespace hacks::tf2::psilent
