/*
 * NoRecoil.hpp
 *
 *  Created on: Dec 10, 2026
 *      Author: HappyKuro
 */

#pragma once

namespace hacks::tf2::norecoil
{
// True when this module wrote the punch correction into the command currently
// being sent. Only meaningful inside the CreateMoveLate stage.
bool WroteThisCommand();

void CreateMoveLate();
void InitRoutine();
} // namespace hacks::tf2::norecoil
