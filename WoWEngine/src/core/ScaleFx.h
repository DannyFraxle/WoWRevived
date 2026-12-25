// MODERN ([Modern] "ScaleFX"): the picture made three times the size each way by ScaleFX, Sp00kyFox's edge
// interpolation for pixel art (libretro's scalefx-pass0..4, ported to the processor; MIT, readme/THIRD-PARTY.txt).
// Every pixel of the result is one of the source's own, taken as it is (all 32 bits), so the colours don't blur and
// the GPU window's Key colour (platform/Gpu3D.h) stays itself. Only the rows that changed since the last picture are
// worked out again, on several threads. No SDL (tests/ScaleFxTests.cpp).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace wow
{
    struct RowPool;

    class ScaleFx
    {
    public:
        static constexpr int Scale = 3;

        // threads: how many at most, the caller's counted; 0 as many as the machine has (no more than 12)
        explicit ScaleFx(int threads = 0);
        ~ScaleFx();
        ScaleFx(const ScaleFx&) = delete;
        ScaleFx& operator=(const ScaleFx&) = delete;

        // the w x h picture's 3w x 3h one (rows one after another), this object's until the next call
        const uint32_t* Apply(const uint32_t* source, int w, int h);
        // how many pixels differ from those Apply was last given (all of them at another size): what the next
        // Apply has to redo, more or less
        size_t Changed(const uint32_t* source, int w, int h) const;

    private:
        struct Metric { float a, b, c, f; };       // pass 0: how far the pixel is from up left, up, up right, right
        struct Strength { float x, y, z, w; };     // pass 1: each corner's

        std::shared_ptr<RowPool> pool;
        int width = 0, height = 0;
        std::vector<uint32_t> last, out;
        std::vector<Metric> metric;
        std::vector<Strength> strength;
        std::vector<uint8_t> varies;               // pass 0: it differs from a neighbour
        std::vector<uint16_t> edges;               // pass 2: corners, horizontal, vertical, orientation: 4 bits each
    };
    // an 8-bit picture (rows of w) upscaled as ScaleFX upscales its colours, still 8-bit: each pixel of the 3w x 3h
    // result is the index of the source pixel ScaleFX took there, so it shades as the picture does. palette: the
    // colours to judge by; index 0 is see-through
    std::vector<uint8_t> ScaleIndexed(const uint8_t* source, int w, int h, const uint32_t* palette);

}
