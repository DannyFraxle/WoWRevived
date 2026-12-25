// MODERN ([Modern] "Dedithering"): which of the frame's pixels are icons or letters, so the dedithering leaves them as
// they are (the owner: "icons ... should be pixel perfect"). The game draws into its frame buffer as ever; this
// notes beside it what an icon or a letter drew, with the value it had then, and puts those back into the dedithered
// copy. A pixel painted over since isn't put back. No SDL (tests/ScaleFxTests.cpp).
#pragma once
#include <cstdint>
#include <vector>

namespace wow
{
    class SharpMask
    {
    public:
        // a sprite no bigger than this each way is an icon (a counter, a health box, a small unit)
        static constexpr int IconSize = 64;

        void Set(bool nowOn) { on = nowOn; }
        // a new frame in this frame buffer: what was noted is forgotten
        void Begin(const uint32_t* frame, int w, int h);
        bool Takes(const uint32_t* frame) const { return on && frame && frame == target; }
        // a pixel an icon or a letter has just drawn
        void Note(const uint32_t* frame, size_t p) { if (Takes(frame)) { values[p] = frame[p]; noted[p] = 1; } }
        // in a dedithered copy of the frame, the noted pixels put back
        void Restore(uint32_t* smoothed, const uint32_t* frame) const;

    private:
        bool on = false;
        const uint32_t* target = nullptr;
        std::vector<uint32_t> values;
        std::vector<uint8_t> noted;
    };
}
