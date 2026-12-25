// Where a frame's drawing goes, for the log's "Frames:" line (players' reports of slowness). The main thread's only.
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

namespace wow::frametimes
{
    enum Part { Scene3D, Effects3D, Commands3D, Panels, RebuildUnits, RebuildRest, PartCount };
    inline uint64_t spent[PartCount]{};

    // the time from here to the end of the block (or to Next, which goes on with another part)
    struct Timer
    {
        using Clock = std::chrono::steady_clock;
        Part part;
        Clock::time_point from = Clock::now();
        explicit Timer(Part p) : part(p) {}
        void Next(Part p)
        {
            const auto now = Clock::now();
            spent[part] += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now - from).count());
            part = p;
            from = now;
        }
        ~Timer() { Next(part); }
    };

    // the parts' milliseconds a frame, then counted afresh
    inline std::string Take(int frames)
    {
        static const char* const Names[PartCount] = { "3D scene", "3D effects", "3D commands", "panels",
                                                      "rebuilding units", "rebuilding the rest" };
        std::string out;
        for (int i = 0; i < PartCount; i++)
        {
            char text[64];
            std::snprintf(text, sizeof text, "%s%s %.1f", i ? ", " : "", Names[i], double(spent[i]) / (1e6 * (frames > 0 ? frames : 1)));
            out += text;
            spent[i] = 0;
        }
        return out;
    }
}
