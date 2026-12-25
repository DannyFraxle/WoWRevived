// What moves is timed by when its frame will be seen, not when it happens to be made. With the screen's refresh
// holding the frames back they're seen evenly, one a refresh, but they're made in bursts (two or three queued, then a
// wait; a long one while the 3D view's units are remade), and movement timed by the making goes in unequal steps,
// seen as a pulsing. No SDL (tests/ScaleFxTests.cpp).
#pragma once
#include <cstdint>

namespace wow
{
    class FramePacer
    {
    public:
        // the time to move on by for a frame made `real` ns after the one before; refresh: the screen's time a frame
        // (0 not known)
        uint64_t Step(uint64_t real, uint64_t refresh)
        {
            // the frames' usual spacing over the last hundred or so: at the screen's rate only then are they held to it
            usual += (double(real < 100000000ull ? real : 100000000ull) - usual) * 0.02;
            if (refresh == 0 || usual < double(refresh) * 0.85 || usual > double(refresh) * 1.15) { owed = 0; return real; }
            owed += int64_t(real);
            // one refresh a frame, leaning a little towards the clock; further off than the queue can be, caught up
            int64_t step = int64_t(refresh) + (owed - int64_t(refresh)) / 50;
            if (owed > int64_t(refresh) * 6 || owed < -int64_t(refresh) * 6) step = owed > 0 ? owed : 0;
            owed -= step;
            return uint64_t(step);
        }

    private:
        double usual = 0;
        int64_t owed = 0;     // the clock's time not yet moved on by
    };
}
