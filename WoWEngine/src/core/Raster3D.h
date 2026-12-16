// MODERN (round 545, V034-PLAN.md Phase 4): a small 3D rasteriser, for the battle map seen from any side (Walk about
// and its view from above, docs/WALKABOUT.md). Triangles with a depth buffer, textured and sampled smoothly (bilinear,
// see-through texels left out by their coverage), drawn at twice the size and averaged down so every edge is smooth.
// No SDL, no battle: a camera, a target and triangles (tests/CoreTests.cpp checks it alone).
//
// World axes as the battle map's: x east, y down the map (south), z up (the landscape's height).
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace wow::r3d
{
    struct Camera
    {
        double x = 0, y = 0, z = 0;     // where it is
        double yaw = 270;               // degrees, the way it looks across the map (270: up the map, the game's own way)
        double pitch = 0;               // degrees down from level
        double fov = 70;                // degrees across
        // a world point into the view: its screen place (in a w x h picture) and its distance ahead; false if it's
        // behind the camera (or nearer than `near`)
        bool Project(double wx, double wy, double wz, int w, int h, double& sx, double& sy, double& depth, double nearPlane = 4) const;
        // the camera's axes: right, up and forward, each three numbers
        void Axes(double r[3], double u[3], double f[3]) const;
    };

    // a picture as a texture: 0xAARRGGBB, alpha 0 see-through
    // (round 548) half: drawn at 50% over what's there (the battle's see-through bursts and smoke), its depth not
    // kept, so it's drawn after everything solid
    // (round 548) tint: when not 0, each texel half its own colour and half the tint's (the 3D view's "what's missing")
    // (shade: a map over the picture, two words a point: each channel's gain (bytes 0xBBGGRR, / 32) and what's added
    // after (bytes, (b - 128) x 2), the shade table's change from the level captured to the level now, fitted; texel
    // u's place in it (u - 0.5) x shadeScale, taken between its four nearest; the 3D Battleview's ground, its fog,
    // new scorch and the lights)
    struct Texture { const uint32_t* px = nullptr; int w = 0, h = 0; bool clampEdges = true; bool half = false; uint32_t tint = 0;
                     const uint32_t* shade = nullptr; int shadeW = 0, shadeH = 0; double shadeScale = 0; };
    struct Shade { double gain[3] = { 1, 1, 1 }, add[3] = { 0, 0, 0 }; };      // (red, green, blue)
    Shade ShadeAt(const Texture& t, double u, double v);
    constexpr uint32_t ShadeNone[2] = { 0x202020u, 0x808080u };     // (the gain 1, nothing added)

    // world point; its texture place in texels; (round 546) its light, for an Indexed texture (0-255, 4 a level)
    struct Vertex { double x = 0, y = 0, z = 0; double u = 0, v = 0; double light = 0; };

    // (round 546) an 8-bit texture in rows of 256 (a WOF's atlas from a material's place: texel (u, v) at
    // px[v * 256 + u], u and v each kept to 0-255 as the game keeps them), coloured through a shade table's levels
    // (levels[n]: 256 colours, 0xRRGGBB), the light between two levels blended; colour 0 see-through when masked.
    // Sampling stays inside the texels box (u0..u1, v0..v1), so a face never takes its neighbours' texels.
    struct Indexed
    {
        const uint8_t* px = nullptr;
        size_t size = 0;
        const uint32_t* const* levels = nullptr;
        int levelCount = 0;
        bool masked = false;
        int u0 = 0, v0 = 0, u1 = 255, v1 = 255;
        // (round 547) a picture of any width (a building's): rows of `width`, u and v kept inside it, not wrapped
        int width = 256;
        bool wrap = true;
        uint32_t tint = 0;      // (round 548) as Texture's
    };

    // (the owner: "buildings behind are sometime appearing over the ones that are closer ... the ones further from the
    // camera should be drawn before the ones closer ... same with units") the battle's view draws its objects one
    // after another by their key (a y: the object's front, the nearer later), the ground between them, so a nearer
    // object is always over a further one. A 3D mesh made from a picture has a depth the picture never showed, so the
    // depth buffer alone put the backs of some buildings over the ones in front. So between two objects the 3D view
    // goes by their keys as the battle does, and by depth only within one object (its own faces) and against the
    // ground (the hills still in front of what's behind them).
    //
    // An object's Order: its key's point (kx, ky: its x and its key, the battle's own) and a point of it (rx, ry, rz)
    // its faces' depths are taken from. Seen from any side the key is the key's point along the way to the camera,
    // level: -(kx cos yaw + ky sin yaw), the key itself from the battle's own angle (yaw 270), taken from the
    // camera's own (the nearer the larger, OrderBehind in front of it to OrderAhead behind it kept apart, the rest as
    // the furthest or nearest). Keys a band of OrderBandSize apart; within a band, the depth from (rx, ry, rz),
    // OrderSpan each way. The 3D view's order value (OrderValue: larger nearer) is its band plus that, over the bands
    // (the GPU keeps it as its depth: a float's 24 bits, so about a tenth of a world unit within an object).
    struct Order { float kx = 0, ky = 0, rx = 0, ry = 0, rz = 0; };
    constexpr double OrderBehind = 10240.0, OrderAhead = 2048.0, OrderBandSize = 2.0, OrderSpan = 192.0;
    constexpr int OrderBands = int((OrderBehind + OrderAhead) / OrderBandSize);
    // the band of an order seen from a camera at (cx, cy) turned `yaw` degrees
    inline double OrderBand(const Order& o, double cx, double cy, double cosYaw, double sinYaw)
    {
        const double key = -((double(o.kx) - cx) * cosYaw + (double(o.ky) - cy) * sinYaw);
        const double b = std::floor((key + OrderBehind) / OrderBandSize);
        return b < 0 ? 0 : b > OrderBands - 1 ? OrderBands - 1 : b;
    }
    // the order value of a point of the object `distance` ahead (less its bias), its reference point `refDistance`
    inline float OrderValue(double band, double refDistance, double distance)
    {
        double local = 0.5 + (refDistance - distance) / (2.0 * OrderSpan);
        local = local < 0 ? 0 : local > 0.9999 ? 0.9999 : local;
        return float((band + local) / double(OrderBands));
    }

    // (V034-PLAN.md 4.3, the GPU's drawing) what draws a picture: Target in software, gpu3d::Painter
    // (platform/Gpu3D.h) through SDL_GPU; the same calls make the same picture
    class Painter
    {
    public:
        virtual ~Painter() = default;
        // (the owner: the nearer drawn over the further) the object the triangles after this are of (null: the ground,
        // the sky and the shadows: by depth alone). An object's triangles go after all the ground's and the shadows'
        virtual void SetOrder(const Order* order) = 0;
        // the sky: from `top` at the picture's top to `horizonColour` at the row the level ground's horizon is on
        virtual void Sky(const Camera& cam, uint32_t top, uint32_t horizonColour) = 0;
        // one triangle: textured (tex) or flat (colour); depthBias pulls it toward the camera (world units: a
        // picture standing on the ground drawn over the ground it stands in)
        virtual void Triangle(const Camera& cam, const Vertex v[3], const Texture* tex, uint32_t colour = 0xFF808080u, double depthBias = 0) = 0;
        // (round 546) the same through an 8-bit texture and a shade table, lit by the corners' light
        virtual void Triangle(const Camera& cam, const Vertex v[3], const Indexed& tex, double depthBias = 0) = 0;
        // (the owner: the shadows moving with their units, then "Shadows are hard edged squares") a shadow's triangle:
        // where it's in front of what's drawn, what's there times its texture's colour there (each channel / 255: the
        // shadow's darkness, soft at its edges), once a sample however many shadows fall on it (a stencil), the depth
        // left as it was
        virtual void Shadow(const Camera& cam, const Vertex v[3], const Texture& tex, double depthBias) = 0;
        // the picture drawn, averaged down into its w x h; false if it couldn't be (out left as it was)
        virtual bool Finish(uint32_t* out) = 0;
    };

    class Target : public Painter
    {
    public:
        // a picture of w x h, drawn at `super` times each way (2: four samples a pixel)
        Target(int w, int h, int super = 2);
        void Clear(uint32_t colour);
        void SetOrder(const Order* o) override { hasOrder = o != nullptr; if (o) order = *o; }
        void Sky(const Camera& cam, uint32_t top, uint32_t horizonColour) override;
        void Triangle(const Camera& cam, const Vertex v[3], const Texture* tex, uint32_t colour = 0xFF808080u, double depthBias = 0) override;
        void Triangle(const Camera& cam, const Vertex v[3], const Indexed& tex, double depthBias = 0) override;
        void Shadow(const Camera& cam, const Vertex v[3], const Texture& tex, double depthBias) override;
        bool Finish(uint32_t* out) override { Resolve(out); return true; }
        // averaged down into a w x h picture
        void Resolve(uint32_t* out) const;
        int Width() const { return w; }
        int Height() const { return h; }
        int Super() const { return super; }
        // (for tests) a sample's colour and depth (1 / distance; 0 nothing drawn)
        uint32_t At(int x, int y) const { return colour[size_t(y) * size_t(sw) + size_t(x)]; }
        float DepthAt(int x, int y) const { return depth[size_t(y) * size_t(sw) + size_t(x)]; }
        int SampleWidth() const { return sw; }
        int SampleHeight() const { return sh; }

    private:
        // the rasteriser: each covered sample's texture place and light to a colour (false: see-through)
        using Shader = bool (*)(const void* ctx, double u, double v, double light, uint32_t& out);
        void Raster(const Camera& cam, const Vertex v[3], double depthBias, Shader shader, const void* ctx);
        int w, h, super, sw, sh;
        std::vector<uint32_t> colour;
        std::vector<float> depth;       // 1 / distance ahead: larger is nearer, 0 empty (the ground's: objects leave it)
        std::vector<float> ordered;     // (SetOrder) the object drawn there's order value (OrderValue), 0 none
        std::vector<uint8_t> shadowed;  // a shadow's fallen there (Shadow's stencil), cleared with the picture
        bool shadowing = false;         // (Raster) a shadow's being drawn
        bool hasOrder = false;          // (SetOrder) the triangles drawn now are an object's, `order`
        Order order;
    };

    // the texel at (u, v), bilinear: false where the texels round it are mostly see-through
    bool Sample(const Texture& t, double u, double v, uint32_t& out);
    // (round 546) an Indexed texel at (u, v) lit by `light`, bilinear: false where it's mostly see-through
    bool Sample(const Indexed& t, double u, double v, double light, uint32_t& out);
}
