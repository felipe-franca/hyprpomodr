#pragma once

#include <sdbus-c++/sdbus-c++.h>

#include <cstdint>
#include <vector>

namespace pomo {

enum class IconMode { Ready, Running, Paused };

// StatusNotifierItem pixmap: (width, height, ARGB32 bytes in network order)
using Pixmap = sdbus::Struct<int32_t, int32_t, std::vector<uint8_t>>;
using Pixmaps = std::vector<Pixmap>;

// A disc in `rgb` with a pie for the remaining fraction (12 o'clock, clockwise).
// Ready: an outlined ring. Rendered at several sizes so the tray can pick one.
Pixmaps render_icon(uint32_t rgb, double remaining_fraction, IconMode mode);

}  // namespace pomo
