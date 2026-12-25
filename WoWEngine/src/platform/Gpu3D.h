// MODERN (V034-PLAN.md 4.3, the GPU's drawing): Walk about's 3D picture drawn through SDL_GPU (Vulkan where there is
// one, else D3D12), the same picture as core/Raster3D.h's software Target: the shaders (shaders/Walk3D.hlsl) sample
// the textures as Raster3D's Sample() does and keep its depth. [Modern] "Walk about GPU" 1 turns it on
// (docs/WALKABOUT.md); WOWENGINE_WALK_COMPARE draws both and logs the difference.
//
// Step 1: the r3d::Painter calls (Begin, Sky, Triangle, Finish), the picture read back into the canvas.
// Step 2: the scene kept on the GPU, in the world's own units, in two layers: Static (the ground, the buildings and
// scenery: made again only when one of them changes) and Dynamic (the units and effects: made again each update of
// the running battle), each vertex with where it was at the update before, so a frame between two updates draws
// them between; the camera comes each frame (SetView). With the window given to the GPU (Attach) the picture goes
// straight to the window: Present shows the game's canvas with the 3D view where the canvas has the Key colour.
#pragma once
#include "core/Raster3D.h"
#include "platform/Video.h"

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUBuffer;
struct SDL_GPUTexture;
struct SDL_GPUTransferBuffer;
struct SDL_GPUCommandBuffer;
struct SDL_GPUSampler;

namespace wow::gpu3d
{
    // (step 2) the frame's place between the battle's last two updates: 0 the one before, 1 the last (main sets it
    // before each frame's drawing)
    inline double frameAlpha = 1.0;
    // (the owner: "add option for Anisotropic filtering") [Modern] "3D anisotropic filtering": at most this many
    // samples a pixel along its footprint's longer axis in the shader (Walk3D.hlsl Taps); 1 (0 in the ini) none, the
    // software's own picture. Set at each battle's start and from the options menu.
    inline int anisotropy = 1;

    // ([Modern] "3D effects") what shaders/Fx3D.hlsl draws over the scene, in the world's units
    struct Fx
    {
        // (numbered as Fx3D.hlsl's) a heat ray from a to b (age 1 pulsed, 2 frost); a shell or bullet at a, its trail
        // to b; a glow at a; a burst of rays at a; a fireball at a; a stream of gunfire, lightning, running rings
        // (age: the line's own strength) or a sticky spray from a to b; a puff of smoke at a; a shock ring round a
        enum Kind { HeatRay, Tracer, Glow, Burst, Fireball, Gunfire, Bolt, Rings, Spray, Smoke, Shock, Blast };      // (Blast: a muzzle's, from a out to b)
        Kind kind = Glow;
        float a[3] = {}, b[3] = {};
        float ra = 1, rb = 1;           // its radius at each end
        float rgb[3] = { 1, 1, 1 };
        float strength = 1;
        float age = 0;                  // (a burst's, a fireball's) 0 new, 1 gone
        float seed = 0;
    };
    // a coloured light along a line (a point's: b its a), lighting what's within `reach` of it
    struct FxLight { float a[3] = {}, b[3] = {}; float reach = 100; float rgb[3] = { 1, 1, 1 }; float strength = 1; };
    // hot air along a line (age under 0), or a blast's ring running out from a (age 0 to 1)
    struct FxHaze { float a[3] = {}, b[3] = {}; float radius = 10; float strength = 4; float age = -1; float seed = 0; };
    struct FxScene
    {
        std::vector<Fx> items;
        std::vector<FxLight> lights;    // (the nearest the middle of the view first: only so many are used)
        std::vector<FxHaze> haze;
        double time = 0;                // seconds, for what moves
        bool Empty() const { return items.empty() && lights.empty() && haze.empty(); }
    };

    class Painter final : public r3d::Painter, public Video::Presenter
    {
    public:
        // the canvas's colour where the 3D view shows through (0xXXRRGGBB, its unused top byte part of it, so
        // nothing the game draws is it)
        static constexpr uint32_t Key = 0x5A01FE02u;

        // the one shared painter, made on first use; nullptr when SDL_GPU has no device here (logged once).
        // WOWENGINE_GPU_DRIVER names the driver to try first (vulkan, direct3d12, metal); vulkan otherwise
        static Painter* Get();
        // the device and all on it let go (before SDL_Quit)
        static void Shutdown();
        const char* Driver() const;

        // --- step 1: one picture, triangle by triangle, read back ---
        // a new picture of w x h drawn at `super` times each way. gen: the pictures' generation, the textures
        // already sent to the GPU kept while it's the same (the caller changes it when any picture changes)
        void Begin(int w, int h, int super, uint64_t gen);
        void SetOrder(const r3d::Order* o) override { hasOrder = o != nullptr; if (o) nowOrder = *o; }
        void Sky(const r3d::Camera& cam, uint32_t top, uint32_t horizonColour) override;
        void Triangle(const r3d::Camera& cam, const r3d::Vertex v[3], const r3d::Texture* tex, uint32_t colour = 0xFF808080u, double depthBias = 0) override;
        void Triangle(const r3d::Camera& cam, const r3d::Vertex v[3], const r3d::Indexed& tex, double depthBias = 0) override;
        void Shadow(const r3d::Camera& cam, const r3d::Vertex v[3], const r3d::Texture& tex, double depthBias) override;
        bool Finish(uint32_t* out) override;

        // --- step 2: the scene kept ---
        enum Layer { Static, Dynamic, LayerCount };
        // the draw's order: the ground, then the shadows (AddShadow's, darkening once), in the first pass; then the
        // objects (r3d::Order): the standing pictures, the models' faces, then the see-through effects, in the second
        // (over the ground's depth, by their order); in each, the Static layer's then the Dynamic's. Solid with an
        // order is ObjSolid; Faces and HalfGroup always an object's (with none given, its own point's: ax, ay)
        enum Group { Solid, Shadows, ObjSolid, Faces, HalfGroup, GroupCount };
        // true while the layer still holds what was made for `key`; else the caller makes it again: StartLayer,
        // then the Adds. A new Static layer empties the Dynamic one too.
        bool LayerCurrent(Layer layer, uint64_t key) const { return layerKey[layer] == key && layerMade[layer]; }
        // a picture kept on the card while the Static layer lasts; call right after StartLayer(Dynamic)
        void Lasting(const uint8_t* px, size_t size);
        void StartLayer(Layer layer, uint64_t key);
        // a triangle in the world; prev (or null: the same) where its corners were at the update before; (ax, ay)
        // the point its distance from the camera is judged by
        // (tex null: flat in `flat`)
        // the shade map the pictures with one (r3d::Texture::shade) are darkened by: copied, sent with the next Draw
        void SetShade(const uint32_t* map, int w, int h);     // (two words a point: r3d::Texture::shade)
        void Add(Layer layer, Group group, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Texture* tex, double bias, double ax, double ay, uint32_t flat = 0xFF808080u, const r3d::Order* order = nullptr);
        void Add(Layer layer, Group group, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Indexed& tex, double bias, double ax, double ay, const r3d::Order* order = nullptr);
        // a picture standing at (x, y, z), turned to the camera: its pixel (px, py) at its point (ax, ay) along the
        // camera's right and up, a pixel a world unit; (px0, py0, pz0) where it stood at the update before
        // a shadow's triangle (r3d::Painter::Shadow), between where it was and where it is
        void AddShadow(Layer layer, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Texture& tex, double bias, double ax, double ay);
        void AddStanding(Layer layer, Group group, double x, double y, double z, double px0, double py0, double pz0,
                         const r3d::Texture& tex, int anchorX, int anchorY, double bias, const r3d::Order* order = nullptr);
        // the frame's camera and sky; the triangles further than `reach` from (cx, cy) left out
        void SetView(const r3d::Camera& cam, double alpha, double cx, double cy, double reach, uint32_t skyTop, uint32_t skyHorizon);
        // the effects over the next Draw's picture (only that one)
        void SetFx(FxScene scene) { fx = std::move(scene); }
        // the scene drawn into a w x h picture at `super` times each way (on the GPU, not yet shown or read)
        bool Draw(int w, int h, int super);
        // the picture Draw made, read back averaged down (waits for the GPU)
        bool ReadBack(uint32_t* out);

        // --- step 2: the window ---
        // the window given to the GPU (no SDL_Renderer on it); false if it couldn't be
        bool Attach(SDL_Window* window) override;
        bool Attached() const { return window != nullptr; }
        // the canvas (0xXXRRGGBB, w x h) shown in the window, letterboxed or stretched, with the last Draw's picture
        // where it has Key (if Draw was this frame); the frame ends here
        bool Present(const uint32_t* pixels, int w, int h, bool stretch) override;

        ~Painter() override;

    private:
        Painter() = default;
        bool Init();
        void Release();
        bool Fail(const char* what);

        // as the shader's Material (16 words)
        struct Material
        {
            uint32_t mode = 0, base = 0;
            int32_t width = 0, height = 0;
            uint32_t flags = 0, levels = 0;
            int32_t levelCount = 0;
            uint32_t tint = 0;
            int32_t u0 = 0, v0 = 0, u1 = 0, v1 = 0;
            uint32_t pad[4] = {};
        };
        static_assert(sizeof(Material) == 64);
        // order: an object's key point (x, y), its point's height, 1 (its point's x and y in extra's z and w); 0s the ground's
        struct Vert { float pos[4]; float prev[4]; float tex[4]; float extra[4]; float order[4]; uint32_t mat; };
        static_assert(sizeof(Vert) == 84);
        // the first pass's (the ground's: two targets, the colour and Ground) and the second's (the objects')
        enum Pipe { Opaque, SkyPipe, ShadowPipe, ObjOpaque, ObjHalf, PipeCount };
        static bool ObjectPipe(Pipe p) { return p == ObjOpaque || p == ObjHalf; }
        static constexpr uint32_t SkyMat = 0xFFFFFFFFu;

        uint32_t MaterialOf(const Material& m);
        uint32_t RgbaOf(const r3d::Texture& t);
        uint32_t BytesOf(const uint8_t* px, size_t size);
        uint32_t LevelsOf(const uint32_t* const* levels, int count);
        uint32_t TextureMaterial(const r3d::Texture* tex, uint32_t flat, bool& half);
        uint32_t IndexedMaterial(const r3d::Indexed& t);
        uint32_t ShadowMaterial(const r3d::Texture& t);     // (a picture whose colour darkens: flag 64)
        static Vert MakeVert(const r3d::Vertex& v, const r3d::Vertex& p, uint32_t mat, double bias, double ax, double ay);
        // an object's order on its vertices (its point in extra's z and w, so it's culled by it too)
        static void SetVertOrder(Vert& v, const r3d::Order& o);
        // the order a triangle's given, else its own point's (an object's with none given)
        static r3d::Order OrderOf(const r3d::Order* given, double ax, double ay, double az);

        // a run of a kept group's vertices and the box round them, so a run out of the camera's view isn't drawn.
        // Runs keep the order the triangles were added in. lo / hi the corners (where each was and is, a standing
        // picture's with its reach to the side); alo / ahi their points', for the distance left out
        struct Chunk { uint32_t first, count; float lo[3], hi[3], alo[2], ahi[2]; };
        static constexpr float ChunkSpan = 512;         // a run's box no wider than this (the ground's tiles: Walk.cpp)
        static constexpr uint32_t ChunkMost = 6144;     // ... and no more vertices than this
        void Bound(Layer layer, Group group, size_t added);     // the last `added` vertices into a run's box
        struct Frustum { double eye[3]; double n[5][3]; double d[5]; };     // inside: n . (p - eye) + d >= 0
        bool Seen(const Chunk& c, const Frustum& f) const;

        // a GPU buffer and the bytes of it sent so far
        struct Store { SDL_GPUBuffer* buffer = nullptr; size_t capacity = 0, sent = 0; };
        bool Ensure(Store& s, size_t bytes, uint32_t usage);
        bool Targets();
        bool Upload();
        bool FxInit();
        bool FxDraw();
        SDL_GPUCommandBuffer* Frame();

        SDL_GPUDevice* device = nullptr;
        bool broken = false;
        SDL_GPUGraphicsPipeline* pipes[PipeCount] = {};
        SDL_GPUGraphicsPipeline* composite = nullptr;
        uint32_t compositeFormat = 0;
        SDL_GPUSampler* nearest = nullptr;
        SDL_GPUSampler* linear = nullptr;
        uint32_t depthFormat = 0;
        SDL_GPUTexture* colour = nullptr;
        SDL_GPUTexture* depth = nullptr;
        SDL_GPUTexture* ground = nullptr;       // (the first pass's second target) the ground's depth, for the objects'
        SDL_GPUSampler* groundSampler = nullptr;
        SDL_GPUTexture* objectDist = nullptr;   // (the objects' pass's second target) their depth, for the effects
        // the effects' pipelines (made when first wanted), their picture, the effects for the next Draw
        SDL_GPUGraphicsPipeline* fxScene = nullptr;
        SDL_GPUGraphicsPipeline* fxQuad = nullptr;
        bool fxBroken = false;
        SDL_GPUTexture* fxColour = nullptr;
        int fxW = 0, fxH = 0;
        FxScene fx;
        // the picture the last Draw ends in (colour, or fxColour), and its size over the picture's
        SDL_GPUTexture* shown = nullptr;
        int shownSuper = 1;
        int targetW = 0, targetH = 0;
        SDL_GPUTransferBuffer* upload = nullptr;
        size_t uploadSize = 0;
        SDL_GPUTransferBuffer* download = nullptr;
        size_t downloadSize = 0;
        Store matBuf, rgbaBuf, bytesBuf, levelsBuf;
        Store shadeBuf;                         // the shade map (a picture's flag 16), sent whole when it changes
        std::vector<uint32_t> shade;
        bool shadeDirty = true;
        Store layerBuf[LayerCount + 1];         // the layers' vertices, and the step 1 picture's (the last)
        SDL_GPUCommandBuffer* frame = nullptr;   // this frame's commands, from the first Draw or Present to the Present
        SDL_Window* window = nullptr;
        SDL_GPUTexture* canvasTex = nullptr;
        int canvasW = 0, canvasH = 0;
        SDL_GPUTransferBuffer* canvasUpload = nullptr;
        bool sceneDrawn = false;                // a Draw this frame, for Present to show
        // (WOWENGINE_GPU_SHOTS=<folder>, for trying it) the window's frames with the view in them saved as it shows
        // them, at the canvas's size (the first 240)
        SDL_GPUTexture* shotTex = nullptr;
        SDL_GPUTransferBuffer* shotDownload = nullptr;
        int shotW = 0, shotH = 0, shots = 0;
        void Shot(SDL_GPUCommandBuffer* cmd, int cw, int ch, bool whole);

        // the picture being drawn
        int w = 0, h = 0, super = 1, sw = 0, sh = 0;
        r3d::Camera cam;                        // the frame's camera, its place between updates, what's drawn round it
        double alpha = 1, cullX = 0, cullY = 0, reach = 0;
        bool cull = false;
        uint32_t skyTop = 0, skyHorizon = 0;
        uint64_t begun = 0;

        // the kept scene: each layer's vertices by group, and its key
        std::vector<Vert> layerVerts[LayerCount];
        uint32_t groupStart[LayerCount][GroupCount + 1] = {};
        std::vector<Vert> groupVerts[LayerCount][GroupCount];      // (while a layer's being made)
        std::vector<Chunk> chunks[LayerCount][GroupCount];         // each group's runs, in order
        uint64_t layerKey[LayerCount] = {};
        bool layerMade[LayerCount] = {};
        bool layerDirty[LayerCount] = {};
        // step 1's picture: its vertices and their pipelines in order (pipeline, vertices)
        std::vector<Vert> verts;
        std::vector<std::pair<Pipe, uint32_t>> runs;
        bool immediate = false;                 // the last picture was step 1's
        bool hasOrder = false;                  // (step 1, SetOrder) the triangles now an object's, `nowOrder`
        r3d::Order nowOrder;

        // the pictures on the GPU: the Static layer's first, the Dynamic layer's after (emptied with it)
        uint64_t gen = 0;
        std::vector<Material> mats;
        std::vector<uint32_t> rgba, bytes, levels;
        struct MatHash { size_t operator()(const Material& m) const; };
        struct MatEq { bool operator()(const Material& a, const Material& b) const; };
        struct Caches
        {
            std::unordered_map<Material, uint32_t, MatHash, MatEq> mats;
            std::map<std::tuple<const void*, int, int>, uint32_t> rgba;
            std::map<std::pair<const void*, size_t>, uint32_t> bytes;
            std::map<std::pair<const void*, int>, uint32_t> levels;
            void Clear() { mats.clear(); rgba.clear(); bytes.clear(); levels.clear(); }
        };
        Caches kept[2];                         // [0] the Static layer's, [1] the Dynamic layer's
        size_t staticMats = 0, staticRgba = 0, staticBytes = 0, staticLevels = 0;     // where the Dynamic layer's start
        int adding = 0;                         // the cache new pictures go into (1 while making the Dynamic layer)
        // the last of each looked up (a run of triangles mostly shares them)
        Material lastMat;
        uint32_t lastMatAt = UINT32_MAX;
        const void* lastPx = nullptr;
        uint32_t lastPxAt = 0;
        const void* lastLevels = nullptr;
        uint32_t lastLevelsAt = 0;
        void ForgetLast() { lastMatAt = UINT32_MAX; lastPx = nullptr; lastLevels = nullptr; }
    };
}
