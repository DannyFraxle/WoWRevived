// MODERN (the HUD scale, docs/MODERN.md): the panels drawn at another size than the picture they lie on.
// The picture is scaled into a buffer of the panels' size, the panels are drawn on that as they are drawn in the
// game (so their see-through parts mix with what is under them), and every pixel the panels changed is put back
// on the picture, scaled; the rest of the picture is left as it was, untouched by the scaling.
#pragma once
#include "core/Dedither.h"
#include "core/FrameTimes.h"
#include "core/RowPool.h"
#include "core/SceneKey.h"
#include "core/ScaleFx.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace wow
{
    // one picture into another of a different size: each pixel the nearest when the target is a whole number of
    // times the source, else the four around it mixed
    inline void PlainScaleInto(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh)
    {
        if (sw == dw && sh == dh) { std::copy(src, src + size_t(sw) * size_t(sh), dst); return; }
        if (dw % sw == 0 && dh % sh == 0 && dw / sw == dh / sh)
        {
            const int n = dw / sw;
            RowPool::Shared()->For(dh, [&](int y) {
                const uint32_t* in = src + size_t(y / n) * size_t(sw);
                uint32_t* out = dst + size_t(y) * size_t(dw);
                for (int x = 0; x < dw; x++) out[x] = in[x / n];
            });
            return;
        }
        // 16.16 steps through the source, sampled at the pixels' middles
        const int64_t stepX = (int64_t(sw) << 16) / dw, stepY = (int64_t(sh) << 16) / dh;
        RowPool::Shared()->For(dh, [&](int y) {      // (on all the processor's threads: a large screen's is millions of pixels)
            int64_t fy = stepY * y + stepY / 2 - 0x8000;
            if (fy < 0) fy = 0;
            const int y0 = std::min(sh - 1, int(fy >> 16)), y1 = std::min(sh - 1, y0 + 1);
            const uint32_t wy = uint32_t(fy & 0xFFFF) >> 8;
            const uint32_t* r0 = src + size_t(y0) * size_t(sw);
            const uint32_t* r1 = src + size_t(y1) * size_t(sw);
            uint32_t* out = dst + size_t(y) * size_t(dw);
            for (int x = 0; x < dw; x++)
            {
                int64_t fx = stepX * x + stepX / 2 - 0x8000;
                if (fx < 0) fx = 0;
                const int x0 = std::min(sw - 1, int(fx >> 16)), x1 = std::min(sw - 1, x0 + 1);
                const uint32_t wx = uint32_t(fx & 0xFFFF) >> 8;
                // (the owner: "green outlines on some of the 2d ui elements in the 3d mode") the 3D view's key is a
                // colour of its own, not to be mixed: the pixel is the key where the key is most of it, else mixed
                // from the others only
                if (r0[x0] == SceneKey || r0[x1] == SceneKey || r1[x0] == SceneKey || r1[x1] == SceneKey)
                {
                    const uint32_t from[4] = { r0[x0], r0[x1], r1[x0], r1[x1] };
                    const uint32_t weight[4] = { (256 - wx) * (256 - wy), wx * (256 - wy), (256 - wx) * wy, wx * wy };
                    uint32_t sum = 0, r = 0, g = 0, b = 0;
                    for (int k = 0; k < 4; k++)
                        if (from[k] != SceneKey)
                        {
                            sum += weight[k];
                            r += ((from[k] >> 16) & 0xFF) * (weight[k] >> 8);
                            g += ((from[k] >> 8) & 0xFF) * (weight[k] >> 8);
                            b += (from[k] & 0xFF) * (weight[k] >> 8);
                        }
                    const uint32_t n = sum >> 8;
                    out[x] = sum < 0x8000 || !n ? SceneKey
                           : 0xFF000000u | std::min(255u, r / n) << 16 | std::min(255u, g / n) << 8 | std::min(255u, b / n);
                    continue;
                }
                auto mix = [&](int shift) {
                    const uint32_t a = (r0[x0] >> shift) & 0xFF, b = (r0[x1] >> shift) & 0xFF;
                    const uint32_t c = (r1[x0] >> shift) & 0xFF, d = (r1[x1] >> shift) & 0xFF;
                    const uint32_t top = a * (256 - wx) + b * wx, bottom = c * (256 - wx) + d * wx;
                    return ((top * (256 - wy) + bottom * wy) >> 16) << shift;
                };
                out[x] = 0xFF000000u | mix(16) | mix(8) | mix(0);
            }
        });
    }

    // ([Modern] "ScaleFX" and "Dedithering") the game's own enlargements (Menu scale, HUD scale, a zoom) put through
    // the filters too, before they're enlarged; main sets these from the settings
    inline bool scaleFxEnlarge = false;
    inline int ditherEnlarge = 0;
    constexpr size_t LargePicture = 1000000;     // source pixels

    inline void ScaleInto(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh)
    {
        if ((scaleFxEnlarge || ditherEnlarge > 0) && dw > sw && dh > sh)
        {
            // (one filter kept for each source size, so what didn't change isn't worked out again)
            struct Filters
            {
                std::unique_ptr<Dedither> dither;
                std::unique_ptr<ScaleFx> fx;
                std::chrono::steady_clock::time_point moved{};    // when most of a large picture last changed
            };
            static std::map<std::pair<int, int>, Filters> kept;
            if (kept.size() > 8) kept.clear();
            Filters& f = kept[{ sw, sh }];
            if (ditherEnlarge > 0)
            {
                if (!f.dither) f.dither = std::make_unique<Dedither>();
                src = f.dither->Apply(src, sw, sh, ditherEnlarge);
            }
            // a large picture in motion (a map scrolling) is only resized, and upscaled once it has been still a
            // moment: ScaleFX on the whole of a large screen is too slow to do every frame
            bool moving = false;
            if (scaleFxEnlarge && size_t(sw) * size_t(sh) >= LargePicture)
            {
                if (!f.fx) f.fx = std::make_unique<ScaleFx>();
                if (f.fx->Changed(src, sw, sh) > size_t(sw) * size_t(sh) / 2)
                {
                    const auto now = std::chrono::steady_clock::now();
                    const bool first = f.moved == std::chrono::steady_clock::time_point{};
                    moving = !first && now - f.moved < std::chrono::milliseconds(250);
                    f.moved = now;
                }
            }
            if (scaleFxEnlarge && !moving)
            {
                // made three times the size, then that brought to the size asked
                if (!f.fx) f.fx = std::make_unique<ScaleFx>();
                src = f.fx->Apply(src, sw, sh);
                sw *= ScaleFx::Scale;
                sh *= ScaleFx::Scale;
            }
        }
        PlainScaleInto(src, sw, sh, dst, dw, dh);
    }

    // picture: pw x ph, already holding what lies under the panels. draw(pixels, w, h) draws the panels on a
    // w x h picture. under / over are buffers kept between frames.
    template <typename DrawPanels>
    void LayPanels(uint32_t* picture, int pw, int ph, int panelW, int panelH, std::vector<uint32_t>& under, std::vector<uint32_t>& over, DrawPanels draw)
    {
        const frametimes::Timer timed(frametimes::Panels);
        if (panelW == pw && panelH == ph) { draw(picture, pw, ph); return; }
        const size_t count = size_t(panelW) * size_t(panelH);
        under.resize(count);
        ScaleInto(picture, pw, ph, under.data(), panelW, panelH);
        over = under;
        draw(over.data(), panelW, panelH);
        // which of the panels' pixels changed, widened by one so a scaled edge takes its neighbours with it
        std::vector<uint8_t> changed(count, 0);
        bool any = false;
        for (int y = 0; y < panelH; y++)
            for (int x = 0; x < panelW; x++)
                if (over[size_t(y) * size_t(panelW) + size_t(x)] != under[size_t(y) * size_t(panelW) + size_t(x)])
                {
                    any = true;
                    for (int j = std::max(0, y - 1); j <= std::min(panelH - 1, y + 1); j++)
                        for (int i = std::max(0, x - 1); i <= std::min(panelW - 1, x + 1); i++) changed[size_t(j) * size_t(panelW) + size_t(i)] = 1;
                }
        if (!any) return;
        under.resize(size_t(pw) * size_t(ph));          // (reused for the scaled panels)
        ScaleInto(over.data(), panelW, panelH, under.data(), pw, ph);
        // (on all the processor's threads, the columns' places worked out once: this goes over every pixel of the
        // picture every frame the panels are scaled)
        std::vector<int> column(static_cast<size_t>(pw));
        for (int x = 0; x < pw; x++) column[size_t(x)] = int(int64_t(x) * panelW / pw);
        RowPool::Shared()->For(ph, [&](int y) {
            const uint8_t* was = changed.data() + size_t(int64_t(y) * panelH / ph) * size_t(panelW);
            uint32_t* out = picture + size_t(y) * size_t(pw);
            const uint32_t* in = under.data() + size_t(y) * size_t(pw);
            for (int x = 0; x < pw; x++)
                if (was[column[size_t(x)]]) out[x] = in[x];
        });
    }
}
