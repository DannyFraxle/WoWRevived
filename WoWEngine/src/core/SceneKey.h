// The canvas's colour where the GPU's 3D view shows through (0xXXRRGGBB, its unused top byte part of it, so nothing
// the game draws is it). It is a bright green: whatever resizes the canvas must not mix it into what lies beside it.
#pragma once
#include <cstdint>

namespace wow
{
    constexpr uint32_t SceneKey = 0x5A01FE02u;
}
