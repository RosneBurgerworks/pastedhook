#include <chrono>
#include "common.hpp"
#include "HookedMethods.hpp"

static settings::Int ui_interval{ "hack.nullgraphics.ui-interval", "100" };

namespace hooked_methods
{
DEFINE_HOOKED_METHOD(VGuiSimulate, void, IEngineVGui *this_)
{
    static std::chrono::steady_clock::time_point last{};
    const auto now = std::chrono::steady_clock::now();
    if (isHackActive() && now - last < std::chrono::milliseconds(*ui_interval))
        return;

    last = now;
    original::VGuiSimulate(this_);
}
} // namespace hooked_methods
