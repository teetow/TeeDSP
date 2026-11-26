#pragma once

#include <QColor>
#include <algorithm>
#include <cstdint>

namespace ui {

// Inferno-flavoured perceptual colormap. Hand-picked nine stops covering the
// full magnitude range from silence (deep blue/black) through magenta and
// orange to a near-white peak. Linear RGB interpolation between stops; close
// enough to the real thing for our spectrogram.
struct ColorStop { float t; uint8_t r, g, b; };
inline constexpr ColorStop kInferno[] = {
    {0.000f,   0,   0,   4},
    {0.125f,  28,  16,  68},
    {0.250f,  66,  10, 104},
    {0.375f, 106,  23, 110},
    {0.500f, 147,  38, 103},
    {0.625f, 188,  55,  84},
    {0.750f, 221,  81,  58},
    {0.875f, 243, 120,  25},
    {1.000f, 252, 255, 164},
};

inline QRgb infernoRgb(float t)
{
    t = std::max(0.0f, std::min(1.0f, t));
    const int n = static_cast<int>(sizeof(kInferno) / sizeof(kInferno[0]));
    for (int i = 1; i < n; ++i) {
        if (t <= kInferno[i].t) {
            const auto &a = kInferno[i - 1];
            const auto &b = kInferno[i];
            const float u = (t - a.t) / (b.t - a.t);
            const int r = static_cast<int>(a.r + u * (b.r - a.r));
            const int g = static_cast<int>(a.g + u * (b.g - a.g));
            const int bl = static_cast<int>(a.b + u * (b.b - a.b));
            return qRgb(r, g, bl);
        }
    }
    return qRgb(kInferno[n - 1].r, kInferno[n - 1].g, kInferno[n - 1].b);
}

} // namespace ui
