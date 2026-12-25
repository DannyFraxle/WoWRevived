// MODERN ([Modern] "Dedithering"): the game's dithered shading smoothed, before ScaleFX (core/ScaleFx.h) can take
// its dots for edges. Each pixel is mixed with those round it that are close to it in colour; one that differs
// strongly is left out, so outlines and lettering stay. 1 light (3 x 3), 2 strong (5 x 5). The GPU window's Key
// colour (top byte 0x5A, platform/Gpu3D.h) is neither changed nor mixed in. Only the rows that changed since the
// last picture are worked out again. No SDL (tests/ScaleFxTests.cpp).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace wow
{
    struct RowPool;

    class Dedither
    {
    public:
        // threads: as ScaleFx's
        explicit Dedither(int threads = 0);
        ~Dedither();
        Dedither(const Dedither&) = delete;
        Dedither& operator=(const Dedither&) = delete;

        // the w x h picture smoothed at strength 1 or 2, this object's until the next call
        const uint32_t* Apply(const uint32_t* source, int w, int h, int strength);

    private:
        std::shared_ptr<RowPool> pool;
        int width = 0, height = 0, made = 0;
        std::vector<uint32_t> last, out;
    };
}
