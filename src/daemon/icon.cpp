#include "icon.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pomo {

namespace {

std::vector<uint8_t> render_one(int size, uint32_t rgb, double frac, IconMode mode) {
    constexpr int kSamples = 4;  // 4x4 supersampling for anti-aliasing
    constexpr double kTrack = 0.28;
    const double c = size / 2.0;
    const double radius = size * 0.47;
    const double ring = std::max(1.25, size * 0.12);
    const auto r = static_cast<uint8_t>(rgb >> 16), g = static_cast<uint8_t>(rgb >> 8), b = static_cast<uint8_t>(rgb);

    std::vector<uint8_t> px(static_cast<size_t>(size) * size * 4);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double alpha = 0;
            for (int sy = 0; sy < kSamples; ++sy) {
                for (int sx = 0; sx < kSamples; ++sx) {
                    const double dx = x + (sx + 0.5) / kSamples - c;
                    const double dy = y + (sy + 0.5) / kSamples - c;
                    const double d = std::hypot(dx, dy);
                    if (d > radius) continue;
                    if (mode == IconMode::Ready) {
                        alpha += d >= radius - ring ? 1.0 : kTrack;
                    } else {
                        double t = std::atan2(dx, -dy) / (2 * std::numbers::pi);
                        if (t < 0) t += 1.0;
                        alpha += t <= frac ? 1.0 : kTrack;
                    }
                }
            }
            alpha /= kSamples * kSamples;
            uint8_t* p = &px[(static_cast<size_t>(y) * size + x) * 4];
            p[0] = static_cast<uint8_t>(std::lround(alpha * 255));
            p[1] = r;
            p[2] = g;
            p[3] = b;
        }
    }
    return px;
}

}  // namespace

Pixmaps render_icon(uint32_t rgb, double remaining_fraction, IconMode mode) {
    const double frac = std::clamp(remaining_fraction, 0.0, 1.0);
    Pixmaps out;
    for (int size : {16, 22, 24, 32, 48, 64}) out.emplace_back(size, size, render_one(size, rgb, frac, mode));
    return out;
}

}  // namespace pomo
