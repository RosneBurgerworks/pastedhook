#include "common.hpp"
#include "hack.hpp"
#include "HookedMethods.hpp"
#include "lagcomp.hpp"

namespace hooked_methods
{
DEFINE_HOOKED_METHOD(FrameStageNotify, void, void *this_, ClientFrameStage_t stage)
{
    if (!isHackActive())
        return original::FrameStageNotify(this_, stage);

    if (stage == FRAME_START)
        hack::PumpEngine();

    original::FrameStageNotify(this_, stage);
    if (stage == FRAME_NET_UPDATE_END)
        lagcomp::onNetUpdateEnd();
    if (stage == FRAME_RENDER_START)
        lagcomp::onRenderStart();
}
} // namespace hooked_methods
