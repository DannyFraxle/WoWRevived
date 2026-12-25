// The window and the frame buffer.
// The game drew each sprite through its own palette (or, in 16-bit mode, its own shade table), so different
// palettes are on screen at once. The frame buffer is therefore true colour (XRGB8888) at the game's resolution,
// scaled to the window with nearest-neighbour filtering and letterboxing.
#pragma once
#include "core/Dedither.h"
#include "core/SharpMask.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace wow
{
    class Video
    {
    public:
        Video() = default;
        ~Video();
        Video(const Video&) = delete;
        Video& operator=(const Video&) = delete;

        // (V034-PLAN.md 4.3, step 2) what shows the frame buffer in place of SDL_Renderer: the GPU's (platform/Gpu3D.h),
        // the window given to it
        struct Presenter
        {
            virtual ~Presenter() = default;
            virtual bool Attach(SDL_Window* window) = 0;
            virtual bool Present(const uint32_t* pixels, int width, int height, bool stretch) = 0;
        };

        // presenter: the window shown through it if it takes the window, else through SDL_Renderer as always
        bool Open(const char* title, int width, int height, bool fullScreen, std::string& error, Presenter* presenter = nullptr);
        bool Presenting() const { return presenter != nullptr; }

        int Width() const { return width; }
        int Height() const { return height; }
        uint32_t* Pixels() { return pixels.data(); }

        // The picture's size changed (the view size, docs/MODERN.md "Resolution"): a new frame buffer and texture
        bool Resize(int width, int height);
        // Stretched over the whole window, or its shape kept with bars (the default)
        void SetStretch(bool on);
        void SetFullScreen(bool on);
        void ToggleFullScreen();
        void Present();
        // MODERN ([Modern] "Dedithering"): 0 off, 1 light, 2 strong (core/Dedither.h), before ScaleFX
        void SetDedither(int strength);
        // the icons and letters noted beside the frame buffer, which the dedithering leaves
        void SetMask(const SharpMask* m) { mask = m; }
        // the picture as it's shown: the frame buffer, dedithered when that's on
        const uint32_t* Shown();

        // Window coordinates (from mouse events) to frame buffer coordinates.
        bool ToGame(float windowX, float windowY, int& x, int& y) const;

        SDL_Window* Window() const { return window; }

    private:
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        Presenter* presenter = nullptr;
        SDL_Texture* texture = nullptr;
        int width = 0, height = 0;
        bool stretch = false;
        void Present_Filter();
        std::vector<uint32_t> pixels;
        std::unique_ptr<Dedither> dedither;
        const SharpMask* mask = nullptr;
        std::vector<uint32_t> smoothed;     // (the dedithered picture with the icons and letters put back)
        int ditherStrength = 0;
    };
}
