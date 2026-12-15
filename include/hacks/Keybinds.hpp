#pragma once

#include "config.h"
#include <settings/Key.hpp>

namespace hacks::shared::keybinds
{
enum class Mode
{
    Hold,
    Release,
    Toggle
};

inline Mode FromKeyMode(int mode)
{
    return mode == 2 ? Mode::Release : mode == 3 ? Mode::Toggle : Mode::Hold;
}

#if ENABLE_VISUALS
void Report(const char *label, settings::Variable<settings::Key> &key, Mode mode, bool active);
#else
inline void Report(const char *, settings::Variable<settings::Key> &, Mode, bool)
{
}
#endif
} // namespace hacks::shared::keybinds
