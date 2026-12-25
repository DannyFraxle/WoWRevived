// MODERN ([Modern] "ScaleFX", a zoomed map): a map upscaled once and kept (an atlas), with what moves over it
// upscaled on its own and laid on top, so that scrolling costs no upscaling of the map. No SDL
// (tests/ScaleFxTests.cpp).
#pragma once
#include "core/RowPool.h"

#include <algorithm>
#include <cstdint>

namespace wow
{
    struct ScaledMap
    {
        static constexpr uint32_t Clear = 0x5AFF00FFu;     // nothing over the map here
        static constexpr int Scale = 3;

        const uint32_t* atlas = nullptr;      // the whole map upscaled: 3 mapW x 3 mapH
        int mapW = 0, mapH = 0;
        const uint32_t* over = nullptr;       // what lies over the map in the view, upscaled: 3 viewW x 3 viewH
        const uint32_t* ground = nullptr;     // the view's part of the map, and the same with its weather: viewW x
        const uint32_t* weathered = nullptr;  // viewH each, the difference laid on the atlas (both null: no weather)
        int viewW = 0, viewH = 0;
        int left = 0, top = 0;                // the view's top left on the map (negative: black beyond the map)

        // one pixel of the view at three times its size
        uint32_t At(int x, int y) const
        {
            const uint32_t o = over[size_t(y) * size_t(viewW * Scale) + size_t(x)];
            if (o != Clear) return o;
            const int mx = left * Scale + x, my = top * Scale + y;
            if (mx < 0 || my < 0 || mx >= mapW * Scale || my >= mapH * Scale) return 0xFF000000u;
            const uint32_t p = atlas[size_t(my) * size_t(mapW * Scale) + size_t(mx)];
            if (!weathered) return p;
            const size_t at = size_t(y / Scale) * size_t(viewW) + size_t(x / Scale);
            const uint32_t a = ground[at], b = weathered[at];
            if (a == b) return p;
            auto shift = [&](int s) { return uint32_t(std::clamp(int(p >> s & 255) + int(b >> s & 255) - int(a >> s & 255), 0, 255)) << s; };
            return (p & 0xFF000000u) | shift(16) | shift(8) | shift(0);
        }

        // the view brought to w x h, the four round each pixel mixed
        void Draw(uint32_t* out, int w, int h) const
        {
            const int sw = viewW * Scale, sh = viewH * Scale;
            const int64_t stepX = (int64_t(sw) << 16) / w, stepY = (int64_t(sh) << 16) / h;
            RowPool::Shared()->For(h, [&](int y) {
                const int64_t fy = std::max<int64_t>(0, stepY * y + stepY / 2 - 0x8000);
                const int y0 = std::min(sh - 1, int(fy >> 16)), y1 = std::min(sh - 1, y0 + 1);
                const uint32_t wy = uint32_t(fy & 0xFFFF) >> 8;
                uint32_t* to = out + size_t(y) * size_t(w);
                for (int x = 0; x < w; x++)
                {
                    const int64_t fx = std::max<int64_t>(0, stepX * x + stepX / 2 - 0x8000);
                    const int x0 = std::min(sw - 1, int(fx >> 16)), x1 = std::min(sw - 1, x0 + 1);
                    const uint32_t wx = uint32_t(fx & 0xFFFF) >> 8;
                    const uint32_t a = At(x0, y0), b = At(x1, y0), c = At(x0, y1), d = At(x1, y1);
                    if (a == b && a == c && a == d) { to[x] = 0xFF000000u | a; continue; }
                    auto mix = [&](int s) {
                        const uint32_t above = (a >> s & 255) * (256 - wx) + (b >> s & 255) * wx;
                        const uint32_t below = (c >> s & 255) * (256 - wx) + (d >> s & 255) * wx;
                        return ((above * (256 - wy) + below * wy) >> 16) << s;
                    };
                    to[x] = 0xFF000000u | mix(16) | mix(8) | mix(0);
                }
            });
        }
    };
}
