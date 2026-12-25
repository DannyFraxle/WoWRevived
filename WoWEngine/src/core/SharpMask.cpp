#include "core/SharpMask.h"

namespace wow
{
    void SharpMask::Begin(const uint32_t* frame, int w, int h)
    {
        target = on ? frame : nullptr;
        if (!on) return;
        const size_t size = size_t(w) * size_t(h);
        values.assign(size, 0);
        noted.assign(size, 0);
    }

    void SharpMask::Restore(uint32_t* smoothed, const uint32_t* frame) const
    {
        for (size_t p = 0; p < noted.size(); p++)
            if (noted[p] && values[p] == frame[p]) smoothed[p] = frame[p];
    }
}
