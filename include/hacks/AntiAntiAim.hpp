#pragma once

#include "cdll_int.h"

namespace hacks::shared::anti_anti_aim
{
void onShot(int target_idx, bool aimed_at_head);
void onHurt(int victim_idx, bool crit);
void frameStageNotify(ClientFrameStage_t stage);
void levelInit();
}
