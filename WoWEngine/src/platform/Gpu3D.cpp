// MODERN (V034-PLAN.md 4.3): see Gpu3D.h.
#include "platform/Gpu3D.h"
#include "platform/shaders/Walk3DShaders.h"
#include "core/Bmp.h"

#include <array>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace wow::gpu3d
{
    namespace
    {
        constexpr double Pi = 3.14159265358979323846;
        constexpr float Near = 4.0f;        // Raster3D's own near plane
        std::unique_ptr<Painter> shared;
        bool tried = false;
        bool Timing() { static const bool on = std::getenv("WOWENGINE_WALK_TIME") != nullptr; return on; }
    }

    Painter* Painter::Get()
    {
        if (tried) return shared && !shared->broken ? shared.get() : nullptr;
        tried = true;
        std::unique_ptr<Painter> p(new Painter());
        if (!p->Init()) return nullptr;
        shared = std::move(p);
        return shared.get();
    }

    void Painter::Shutdown() { shared.reset(); }

    Painter::~Painter() { Release(); }

    const char* Painter::Driver() const { return device ? SDL_GetGPUDeviceDriver(device) : "none"; }

    bool Painter::Fail(const char* what)
    {
        SDL_Log("Walk about GPU: %s failed (%s); drawing in software", what, SDL_GetError());
        if (frame) { SDL_CancelGPUCommandBuffer(frame); frame = nullptr; }
        broken = true;
        return false;
    }

    bool Painter::Init()
    {
        const SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL;
        std::vector<const char*> names;
        const char* want = std::getenv("WOWENGINE_GPU_DRIVER");
        if (want && *want) names.push_back(want);
        names.push_back("vulkan");
        names.push_back(nullptr);       // whatever SDL picks
        for (const char* n : names)
        {
            device = SDL_CreateGPUDevice(formats, std::getenv("WOWENGINE_GPU_DEBUG") != nullptr, n);
            if (device) break;
        }
        if (!device) { SDL_Log("Walk about GPU: no SDL_GPU device (%s); drawing in software", SDL_GetError()); return false; }

        const SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(device);
        const bool spirv = (have & SDL_GPU_SHADERFORMAT_SPIRV) != 0;
        if (!spirv && !(have & SDL_GPU_SHADERFORMAT_DXIL)) return Fail("finding a shader format");
        auto shader = [&](const unsigned char* sp, size_t spSize, const unsigned char* dx, size_t dxSize, bool vertex,
                          uint32_t storage, uint32_t uniforms, uint32_t samplers = 0) -> SDL_GPUShader* {
            SDL_GPUShaderCreateInfo info{};
            info.code = spirv ? sp : dx;
            info.code_size = spirv ? spSize : dxSize;
            info.entrypoint = vertex ? "VsMain" : "PsMain";
            info.format = spirv ? SDL_GPU_SHADERFORMAT_SPIRV : SDL_GPU_SHADERFORMAT_DXIL;
            info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
            info.num_storage_buffers = storage;
            info.num_uniform_buffers = uniforms;
            info.num_samplers = samplers;
            return SDL_CreateGPUShader(device, &info);
        };
        using namespace shaders;
        SDL_GPUShader* vs = shader(VertexSpirv, sizeof VertexSpirv, VertexDxil, sizeof VertexDxil, true, 0, 1);
        SDL_GPUShader* fs = shader(FragmentSpirv, sizeof FragmentSpirv, FragmentDxil, sizeof FragmentDxil, false, 5, 1);
        // (the objects' pass) the ground's depth sampled, then the same buffers
        SDL_GPUShader* ofs = shader(ObjectFragmentSpirv, sizeof ObjectFragmentSpirv, ObjectFragmentDxil, sizeof ObjectFragmentDxil, false, 5, 1, 1);
        if (!vs || !fs || !ofs)
        {
            for (SDL_GPUShader* sh : { vs, fs, ofs }) if (sh) SDL_ReleaseGPUShader(device, sh);
            return Fail("making the shaders");
        }
        // (the first pass's second target) the ground's depth, a float a sample, read by the objects' pass
        if (!SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_R32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                          SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER))
        {
            for (SDL_GPUShader* sh : { vs, fs, ofs }) SDL_ReleaseGPUShader(device, sh);
            return Fail("finding a float target for the ground's depth");
        }
        {
            SDL_GPUSamplerCreateInfo si{};
            si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
            si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            groundSampler = SDL_CreateGPUSampler(device, &si);
        }

        // the depth: a float's, as the software's (D24 where there's no D32)
        // (with a stencil, for the shadows: each sample darkened once)
        depthFormat = SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
            ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT : SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;

        SDL_GPUVertexBufferDescription vb{};
        vb.slot = 0;
        vb.pitch = sizeof(Vert);
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute attrs[6]{};
        attrs[0] = { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vert, pos) };
        attrs[1] = { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vert, prev) };
        attrs[2] = { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vert, tex) };
        attrs[3] = { 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vert, extra) };
        attrs[4] = { 4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(Vert, mat) };
        attrs[5] = { 5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vert, order) };
        for (int p = 0; p < PipeCount; p++)
        {
            SDL_GPUColorTargetDescription cts[2]{};
            SDL_GPUColorTargetDescription& ct = cts[0];
            ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            // the first pass's second target: the ground's depth (a shadow leaves it as it was)
            cts[1].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
            // (nor a see-through effect the objects' one)
            if (p == ShadowPipe || p == ObjHalf) { cts[1].blend_state.enable_color_write_mask = true; cts[1].blend_state.color_write_mask = 0; }
            if (p == ObjHalf)
            {
                // half over what's there (the see-through effects)
                ct.blend_state.enable_blend = true;
                ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            }
            if (p == ShadowPipe)
            {
                // what's there times the shadow's darkness
                ct.blend_state.enable_blend = true;
                ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_COLOR;
                ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            }
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vs;
            info.fragment_shader = ObjectPipe(Pipe(p)) ? ofs : fs;
            info.vertex_input_state.vertex_buffer_descriptions = &vb;
            info.vertex_input_state.num_vertex_buffers = 1;
            info.vertex_input_state.vertex_attributes = attrs;
            info.vertex_input_state.num_vertex_attributes = 6;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;       // both faces, as the software
            info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
            info.rasterizer_state.enable_depth_clip = true;                // the near plane cuts, as the software's
            // larger nearer (1 / distance), as the software's depth; the sky neither tested nor kept
            info.depth_stencil_state.enable_depth_test = p != SkyPipe;
            // (the objects' pass: their order values, larger nearer too)
            info.depth_stencil_state.enable_depth_write = p == Opaque || p == ObjOpaque;
            info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER;
            if (p == ShadowPipe)
            {
                // once a sample: where the stencil's still 0, which it then isn't
                SDL_GPUStencilOpState once{};
                once.compare_op = SDL_GPU_COMPAREOP_EQUAL;
                once.pass_op = SDL_GPU_STENCILOP_INCREMENT_AND_CLAMP;
                once.fail_op = SDL_GPU_STENCILOP_KEEP;
                once.depth_fail_op = SDL_GPU_STENCILOP_KEEP;
                info.depth_stencil_state.enable_stencil_test = true;
                info.depth_stencil_state.front_stencil_state = once;
                info.depth_stencil_state.back_stencil_state = once;
                info.depth_stencil_state.compare_mask = 0xFF;
                info.depth_stencil_state.write_mask = 0xFF;
            }
            info.target_info.color_target_descriptions = cts;
            info.target_info.num_color_targets = 2;
            info.target_info.depth_stencil_format = SDL_GPUTextureFormat(depthFormat);
            info.target_info.has_depth_stencil_target = true;
            pipes[p] = SDL_CreateGPUGraphicsPipeline(device, &info);
            if (!pipes[p]) break;
        }
        SDL_ReleaseGPUShader(device, vs);
        SDL_ReleaseGPUShader(device, fs);
        SDL_ReleaseGPUShader(device, ofs);
        for (SDL_GPUGraphicsPipeline* p : pipes) if (!p) return Fail("making the pipelines");
        if (!groundSampler) return Fail("making the ground's sampler");
        {
            SDL_GPUSamplerCreateInfo si{};
            si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
            si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
            linear = SDL_CreateGPUSampler(device, &si);
        }
        if (!linear) return Fail("making the smooth sampler");
        SDL_Log("Walk about GPU: drawing through %s (%s shaders)", SDL_GetGPUDeviceDriver(device), spirv ? "SPIR-V" : "DXIL");
        return true;
    }

    void Painter::Release()
    {
        if (!device) return;
        if (frame) { SDL_CancelGPUCommandBuffer(frame); frame = nullptr; }
        SDL_WaitForGPUIdle(device);
        for (SDL_GPUGraphicsPipeline*& p : pipes) { if (p) SDL_ReleaseGPUGraphicsPipeline(device, p); p = nullptr; }
        if (composite) SDL_ReleaseGPUGraphicsPipeline(device, composite);
        if (fxScene) SDL_ReleaseGPUGraphicsPipeline(device, fxScene);
        if (fxQuad) SDL_ReleaseGPUGraphicsPipeline(device, fxQuad);
        if (nearest) SDL_ReleaseGPUSampler(device, nearest);
        if (linear) SDL_ReleaseGPUSampler(device, linear);
        if (groundSampler) SDL_ReleaseGPUSampler(device, groundSampler);
        for (Store* s : { &matBuf, &rgbaBuf, &bytesBuf, &levelsBuf, &layerBuf[0], &layerBuf[1], &layerBuf[2] })
        {
            if (s->buffer) SDL_ReleaseGPUBuffer(device, s->buffer);
            *s = {};
        }
        for (SDL_GPUTexture* t : { colour, depth, ground, objectDist, fxColour, canvasTex, shotTex }) if (t) SDL_ReleaseGPUTexture(device, t);
        for (SDL_GPUTransferBuffer* t : { upload, download, canvasUpload, shotDownload }) if (t) SDL_ReleaseGPUTransferBuffer(device, t);
        if (window) SDL_ReleaseWindowFromGPUDevice(device, window);
        SDL_DestroyGPUDevice(device);
        device = nullptr;
    }

    // --- the pictures on the GPU ---

    size_t Painter::MatHash::operator()(const Material& m) const
    {
        // FNV-1a over its words
        uint32_t w[16];
        std::memcpy(w, &m, sizeof w);
        uint64_t h = 1469598103934665603ull;
        for (uint32_t x : w) { h ^= x; h *= 1099511628211ull; }
        return size_t(h);
    }

    bool Painter::MatEq::operator()(const Material& a, const Material& b) const { return std::memcmp(&a, &b, sizeof a) == 0; }

    uint32_t Painter::MaterialOf(const Material& m)
    {
        if (lastMatAt != UINT32_MAX && std::memcmp(&m, &lastMat, sizeof m) == 0) return lastMatAt;
        uint32_t at = UINT32_MAX;
        for (int c = 0; c <= adding && at == UINT32_MAX; c++)
            if (auto it = kept[c].mats.find(m); it != kept[c].mats.end()) at = it->second;
        if (at == UINT32_MAX)
        {
            at = uint32_t(mats.size());
            mats.push_back(m);
            kept[adding].mats.emplace(m, at);
        }
        lastMat = m;
        lastMatAt = at;
        return at;
    }

    uint32_t Painter::RgbaOf(const r3d::Texture& t)
    {
        if (t.px == lastPx && lastPx) return lastPxAt;
        const auto key = std::make_tuple(static_cast<const void*>(t.px), t.w, t.h);
        uint32_t at = UINT32_MAX;
        for (int c = 0; c <= adding && at == UINT32_MAX; c++)
            if (auto it = kept[c].rgba.find(key); it != kept[c].rgba.end()) at = it->second;
        if (at == UINT32_MAX)
        {
            at = uint32_t(rgba.size());
            rgba.insert(rgba.end(), t.px, t.px + size_t(t.w) * size_t(t.h));
            kept[adding].rgba.emplace(key, at);
        }
        lastPx = t.px; lastPxAt = at;
        return at;
    }

    uint32_t Painter::BytesOf(const uint8_t* px, size_t size)
    {
        if (px == lastPx && lastPx) return lastPxAt;
        const auto key = std::make_pair(static_cast<const void*>(px), size);
        uint32_t at = UINT32_MAX;
        for (int c = 0; c <= adding && at == UINT32_MAX; c++)
            if (auto it = kept[c].bytes.find(key); it != kept[c].bytes.end()) at = it->second;
        if (at == UINT32_MAX)
        {
            at = uint32_t(bytes.size() * 4);
            bytes.resize(bytes.size() + (size + 3) / 4, 0);
            std::memcpy(&bytes[at / 4], px, size);      // (little-endian: byte i at bits (i & 3) * 8 of its word)
            kept[adding].bytes.emplace(key, at);
        }
        lastPx = px; lastPxAt = at;
        return at;
    }

    void Painter::Lasting(const uint8_t* px, size_t size)
    {
        if (!px || !size || kept[0].bytes.count({ px, size })) return;
        // (only before anything of the Dynamic layer's: what's at the front stays when that's made again)
        if (adding == 1 && bytes.size() != staticBytes) return;
        const uint32_t at = uint32_t(bytes.size() * 4);
        bytes.resize(bytes.size() + (size + 3) / 4, 0);
        std::memcpy(&bytes[at / 4], px, size);
        kept[0].bytes.emplace(std::make_pair(static_cast<const void*>(px), size), at);
        if (adding == 1) staticBytes = bytes.size();
    }

    uint32_t Painter::LevelsOf(const uint32_t* const* lv, int count)
    {
        if (lv == lastLevels && lastLevels) return lastLevelsAt;
        const auto key = std::make_pair(static_cast<const void*>(lv), count);
        uint32_t at = UINT32_MAX;
        for (int c = 0; c <= adding && at == UINT32_MAX; c++)
            if (auto it = kept[c].levels.find(key); it != kept[c].levels.end()) at = it->second;
        if (at == UINT32_MAX)
        {
            at = uint32_t(levels.size());
            for (int i = 0; i < count; i++) levels.insert(levels.end(), lv[i], lv[i] + 256);
            kept[adding].levels.emplace(key, at);
        }
        lastLevels = lv; lastLevelsAt = at;
        return at;
    }

    void Painter::SetShade(const uint32_t* map, int w, int h)
    {
        const size_t n = map && w > 0 && h > 0 ? size_t(w) * size_t(h) * 2 : 0;
        shade.assign(map, map + n);
        shadeDirty = true;
    }

    uint32_t Painter::TextureMaterial(const r3d::Texture* tex, uint32_t flat, bool& half)
    {
        Material m;
        half = false;
        if (!tex)
        {
            m.mode = 0;
            m.tint = flat;
            return MaterialOf(m);
        }
        if (!tex->px || tex->w <= 0 || tex->h <= 0) return UINT32_MAX;     // (an empty picture: Sample() draws nothing)
        m.mode = 1;
        m.base = RgbaOf(*tex);
        m.width = tex->w; m.height = tex->h;
        m.flags = (tex->clampEdges ? 1u : 0u) | (tex->half ? 2u : 0u);
        m.tint = tex->tint;
        if (tex->shade && tex->shadeW > 0 && tex->shadeH > 0)
        {
            m.flags |= 16u;
            m.pad[0] = uint32_t(tex->shadeW); m.pad[1] = uint32_t(tex->shadeH);
            const float scale = float(tex->shadeScale);
            std::memcpy(&m.pad[2], &scale, 4);
        }
        half = tex->half;
        return MaterialOf(m);
    }

    uint32_t Painter::IndexedMaterial(const r3d::Indexed& t)
    {
        if (!t.px || !t.levels || t.levelCount <= 0 || t.size == 0 || t.width <= 0) return UINT32_MAX;
        Material m;
        m.mode = 2;
        m.base = BytesOf(t.px, t.size);
        m.width = t.width;
        m.height = int32_t(std::min<size_t>(t.size, 0x7FFFFFFF));
        m.flags = (t.wrap ? 4u : 0u) | (t.masked ? 8u : 0u);
        m.levels = LevelsOf(t.levels, t.levelCount);
        m.levelCount = t.levelCount;
        m.tint = t.tint;
        m.u0 = t.u0; m.v0 = t.v0; m.u1 = t.u1; m.v1 = t.v1;
        return MaterialOf(m);
    }

    Painter::Vert Painter::MakeVert(const r3d::Vertex& v, const r3d::Vertex& p, uint32_t mat, double bias, double ax, double ay)
    {
        Vert o{};
        o.pos[0] = float(v.x); o.pos[1] = float(v.y); o.pos[2] = float(v.z);
        o.prev[0] = float(p.x); o.prev[1] = float(p.y); o.prev[2] = float(p.z);
        o.tex[0] = float(v.u); o.tex[1] = float(v.v); o.tex[2] = float(v.light); o.tex[3] = float(bias);
        o.extra[2] = float(ax); o.extra[3] = float(ay);
        o.mat = mat;
        return o;
    }

    void Painter::SetVertOrder(Vert& v, const r3d::Order& o)
    {
        v.order[0] = o.kx; v.order[1] = o.ky; v.order[2] = o.rz; v.order[3] = 1;
        v.extra[2] = o.rx; v.extra[3] = o.ry;
    }

    r3d::Order Painter::OrderOf(const r3d::Order* given, double ax, double ay, double az)
    {
        if (given) return *given;
        r3d::Order o;
        o.kx = o.rx = float(ax); o.ky = o.ry = float(ay); o.rz = float(az);
        return o;
    }

    // --- step 1: one picture ---

    void Painter::Begin(int w_, int h_, int super_, uint64_t gen_)
    {
        w = std::max(1, w_); h = std::max(1, h_); super = std::clamp(super_, 1, 4);
        begun = SDL_GetTicksNS();
        verts.clear();
        runs.clear();
        immediate = true;
        cull = false;
        hasOrder = false;
        alpha = 1;
        if (gen_ != gen)
        {
            // the pictures changed: all sent again (the buffers kept, overwritten from the start); the kept layers
            // lose their pictures with them
            gen = gen_;
            mats.clear(); rgba.clear(); bytes.clear(); levels.clear();
            for (Store* st : { &matBuf, &rgbaBuf, &bytesBuf, &levelsBuf }) st->sent = 0;
            kept[0].Clear(); kept[1].Clear();
            ForgetLast();
            adding = 0;
            for (int l = 0; l < LayerCount; l++) layerMade[l] = false;
        }
    }

    void Painter::Sky(const r3d::Camera& c, uint32_t top, uint32_t horizonColour)
    {
        cam = c;
        skyTop = top; skyHorizon = horizonColour;
        const float corners[3][2] = { { -1, -1 }, { 3, -1 }, { -1, 3 } };
        for (const auto& k : corners)
        {
            Vert v{};
            v.pos[0] = k[0]; v.pos[1] = k[1]; v.pos[3] = 1;
            v.mat = SkyMat;
            verts.push_back(v);
        }
        if (runs.empty() || runs.back().first != SkyPipe) runs.emplace_back(SkyPipe, 0);
        runs.back().second += 3;
    }

    void Painter::Triangle(const r3d::Camera& c, const r3d::Vertex v[3], const r3d::Texture* tex, uint32_t flat, double bias)
    {
        cam = c;
        bool half = false;
        const uint32_t mat = TextureMaterial(tex, flat, half);
        if (mat == UINT32_MAX) return;
        // (an object's, or the ground's; see-through, always an object's)
        const bool object = hasOrder || half;
        const r3d::Order o = OrderOf(hasOrder ? &nowOrder : nullptr, v[0].x, v[0].y, v[0].z);
        for (int k = 0; k < 3; k++)
        {
            verts.push_back(MakeVert(v[k], v[k], mat, bias, 0, 0));
            if (object) SetVertOrder(verts.back(), o);
        }
        const Pipe pipe = half ? ObjHalf : object ? ObjOpaque : Opaque;
        if (runs.empty() || runs.back().first != pipe) runs.emplace_back(pipe, 0);
        runs.back().second += 3;
    }

    void Painter::Triangle(const r3d::Camera& c, const r3d::Vertex v[3], const r3d::Indexed& t, double bias)
    {
        cam = c;
        const uint32_t mat = IndexedMaterial(t);
        if (mat == UINT32_MAX) return;
        for (int k = 0; k < 3; k++)
        {
            verts.push_back(MakeVert(v[k], v[k], mat, bias, 0, 0));
            if (hasOrder) SetVertOrder(verts.back(), nowOrder);
        }
        const Pipe pipe = hasOrder ? ObjOpaque : Opaque;
        if (runs.empty() || runs.back().first != pipe) runs.emplace_back(pipe, 0);
        runs.back().second += 3;
    }

    bool Painter::Finish(uint32_t* out)
    {
        immediate = true;
        return Draw(w, h, super) && ReadBack(out);
    }

    // --- step 2: the kept scene ---

    void Painter::StartLayer(Layer layer, uint64_t key)
    {
        if (layer == Static)
        {
            // everything sent again, the Dynamic layer made again after it
            mats.clear(); rgba.clear(); bytes.clear(); levels.clear();
            for (Store* st : { &matBuf, &rgbaBuf, &bytesBuf, &levelsBuf }) st->sent = 0;
            kept[0].Clear(); kept[1].Clear();
            gen = 0;        // (step 1's pictures gone too)
            adding = 0;
            layerMade[Dynamic] = false;
            for (auto& g : groupVerts[Dynamic]) g.clear();
            for (auto& g : chunks[Dynamic]) g.clear();
            layerDirty[Dynamic] = true;
        }
        else
        {
            // the Dynamic layer's pictures dropped, the Static layer's kept
            if (adding == 0) { staticMats = mats.size(); staticRgba = rgba.size(); staticBytes = bytes.size(); staticLevels = levels.size(); }
            mats.resize(staticMats); rgba.resize(staticRgba); bytes.resize(staticBytes); levels.resize(staticLevels);
            // (what's after them on the GPU is the old Dynamic layer's: sent again from there)
            matBuf.sent = std::min(matBuf.sent, staticMats * sizeof(Material));
            rgbaBuf.sent = std::min(rgbaBuf.sent, staticRgba * 4);
            bytesBuf.sent = std::min(bytesBuf.sent, staticBytes * 4);
            levelsBuf.sent = std::min(levelsBuf.sent, staticLevels * 4);
            kept[1].Clear();
            adding = 1;
        }
        ForgetLast();
        for (auto& g : groupVerts[layer]) g.clear();
        for (auto& g : chunks[layer]) g.clear();
        layerKey[layer] = key;
        layerMade[layer] = true;
        layerDirty[layer] = true;
    }

    void Painter::Add(Layer layer, Group group, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Texture* tex, double bias, double ax, double ay, uint32_t flat, const r3d::Order* order)
    {
        bool half = false;
        const uint32_t mat = TextureMaterial(tex, flat, half);
        if (mat == UINT32_MAX) return;
        // the ground's (Solid with no order) or an object's
        if (group == Solid && order) group = ObjSolid;
        if (half) group = HalfGroup;
        const bool object = group == ObjSolid || group == Faces || group == HalfGroup;
        const r3d::Order o = OrderOf(order, ax, ay, v[0].z);
        auto& out = groupVerts[layer][group];
        for (int k = 0; k < 3; k++)
        {
            out.push_back(MakeVert(v[k], prev ? prev[k] : v[k], mat, bias, ax, ay));
            if (object) SetVertOrder(out.back(), o);
        }
        Bound(layer, group, 3);
    }

    void Painter::Add(Layer layer, Group group, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Indexed& t, double bias, double ax, double ay, const r3d::Order* order)
    {
        const uint32_t mat = IndexedMaterial(t);
        if (mat == UINT32_MAX) return;
        if (group == Solid && order) group = ObjSolid;
        const bool object = group == ObjSolid || group == Faces || group == HalfGroup;
        const r3d::Order o = OrderOf(order, ax, ay, v[0].z);
        auto& out = groupVerts[layer][group];
        for (int k = 0; k < 3; k++)
        {
            out.push_back(MakeVert(v[k], prev ? prev[k] : v[k], mat, bias, ax, ay));
            if (object) SetVertOrder(out.back(), o);
        }
        Bound(layer, group, 3);
    }

    uint32_t Painter::ShadowMaterial(const r3d::Texture& t)
    {
        if (!t.px || t.w <= 0 || t.h <= 0) return UINT32_MAX;
        Material m;
        m.mode = 1;
        m.base = RgbaOf(t);
        m.width = t.w; m.height = t.h;
        m.flags = (t.clampEdges ? 1u : 0u) | 64u;
        return MaterialOf(m);
    }

    void Painter::Shadow(const r3d::Camera& c, const r3d::Vertex v[3], const r3d::Texture& t, double bias)
    {
        cam = c;
        const uint32_t mat = ShadowMaterial(t);
        if (mat == UINT32_MAX) return;
        for (int k = 0; k < 3; k++) verts.push_back(MakeVert(v[k], v[k], mat, bias, 0, 0));
        if (runs.empty() || runs.back().first != ShadowPipe) runs.emplace_back(ShadowPipe, 0);
        runs.back().second += 3;
    }

    void Painter::AddShadow(Layer layer, const r3d::Vertex v[3], const r3d::Vertex* prev, const r3d::Texture& t, double bias, double ax, double ay)
    {
        const uint32_t mat = ShadowMaterial(t);
        if (mat == UINT32_MAX) return;
        auto& out = groupVerts[layer][Shadows];
        for (int k = 0; k < 3; k++) out.push_back(MakeVert(v[k], prev ? prev[k] : v[k], mat, bias, ax, ay));
        Bound(layer, Shadows, 3);
    }

    void Painter::AddStanding(Layer layer, Group group, double x, double y, double z, double px0, double py0, double pz0,
                              const r3d::Texture& tex, int anchorX, int anchorY, double bias, const r3d::Order* order)
    {
        bool half = false;
        const uint32_t mat = TextureMaterial(&tex, 0, half);
        if (mat == UINT32_MAX) return;
        // (a standing picture's always an object: its own point's order with none given)
        if (group == Solid) group = ObjSolid;
        if (half) group = HalfGroup;
        const r3d::Order ord = OrderOf(order, x, y, z);
        auto corner = [&](int cx, int cy) {
            Vert o{};
            o.pos[0] = float(x); o.pos[1] = float(y); o.pos[2] = float(z);
            o.prev[0] = float(px0); o.prev[1] = float(py0); o.prev[2] = float(pz0);
            o.tex[0] = float(cx); o.tex[1] = float(cy); o.tex[3] = float(bias);
            o.extra[0] = float(cx - anchorX); o.extra[1] = float(anchorY - cy);     // along the camera's right and up
            o.extra[2] = float(x); o.extra[3] = float(y);
            o.mat = mat;
            SetVertOrder(o, ord);
            return o;
        };
        const Vert a = corner(0, 0), b = corner(tex.w, 0), c = corner(tex.w, tex.h), d = corner(0, tex.h);
        auto& out = groupVerts[layer][group];
        out.insert(out.end(), { a, b, c, a, c, d });
        Bound(layer, group, 6);
    }

    // --- what's out of view left undrawn ---

    void Painter::Bound(Layer layer, Group group, size_t added)
    {
        const auto& verts_ = groupVerts[layer][group];
        Chunk one{ uint32_t(verts_.size() - added), uint32_t(added), { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f },
                   { 1e30f, 1e30f }, { -1e30f, -1e30f } };
        for (size_t i = verts_.size() - added; i < verts_.size(); i++)
        {
            const Vert& v = verts_[i];
            // (a standing picture's corner: out from its point along the camera's right and up, however it's turned)
            const float out = std::sqrt(v.extra[0] * v.extra[0] + v.extra[1] * v.extra[1]);
            for (int k = 0; k < 3; k++)
            {
                one.lo[k] = std::min(one.lo[k], std::min(v.pos[k], v.prev[k]) - out);
                one.hi[k] = std::max(one.hi[k], std::max(v.pos[k], v.prev[k]) + out);
            }
            for (int k = 0; k < 2; k++)
            {
                one.alo[k] = std::min(one.alo[k], v.extra[2 + k]);
                one.ahi[k] = std::max(one.ahi[k], v.extra[2 + k]);
            }
        }
        auto& list = chunks[layer][group];
        if (!list.empty())
        {
            Chunk& last = list.back();
            const bool fits = last.count + one.count <= ChunkMost &&
                std::max(last.hi[0], one.hi[0]) - std::min(last.lo[0], one.lo[0]) <= ChunkSpan &&
                std::max(last.hi[1], one.hi[1]) - std::min(last.lo[1], one.lo[1]) <= ChunkSpan;
            if (fits)
            {
                last.count += one.count;
                for (int k = 0; k < 3; k++) { last.lo[k] = std::min(last.lo[k], one.lo[k]); last.hi[k] = std::max(last.hi[k], one.hi[k]); }
                for (int k = 0; k < 2; k++) { last.alo[k] = std::min(last.alo[k], one.alo[k]); last.ahi[k] = std::max(last.ahi[k], one.ahi[k]); }
                return;
            }
        }
        list.push_back(one);
    }

    bool Painter::Seen(const Chunk& c, const Frustum& f) const
    {
        // (past the reach: every point of it, as the vertex shader leaves each out)
        if (cull)
        {
            const double dx = std::max({ c.alo[0] - cullX, 0.0, cullX - c.ahi[0] });
            const double dy = std::max({ c.alo[1] - cullY, 0.0, cullY - c.ahi[1] });
            if (dx * dx + dy * dy > (reach + 1) * (reach + 1)) return false;
        }
        for (int p = 0; p < 5; p++)
        {
            // the box's corner furthest inside this side of the view: out if even that one's outside (a unit to spare)
            double s = f.d[p];
            for (int k = 0; k < 3; k++) s += f.n[p][k] * ((f.n[p][k] >= 0 ? c.hi[k] : c.lo[k]) - f.eye[k]);
            if (s < -1) return false;
        }
        return true;
    }

    void Painter::SetView(const r3d::Camera& c, double a, double cx, double cy, double r, uint32_t top, uint32_t horizonColour)
    {
        cam = c;
        alpha = std::clamp(a, 0.0, 1.0);
        cullX = cx; cullY = cy; reach = r;
        cull = true;
        skyTop = top; skyHorizon = horizonColour;
        immediate = false;
    }

    // --- drawing ---

    bool Painter::Ensure(Store& s, size_t need, uint32_t usage)
    {
        need = std::max<size_t>(need, 256);
        if (s.buffer && s.capacity >= need) return true;
        if (s.buffer) SDL_ReleaseGPUBuffer(device, s.buffer);
        SDL_GPUBufferCreateInfo info{};
        info.usage = usage;
        info.size = uint32_t(std::max(need, s.capacity * 2));
        s.buffer = SDL_CreateGPUBuffer(device, &info);
        s.capacity = s.buffer ? info.size : 0;
        s.sent = 0;     // (a new buffer: all of it sent again)
        return s.buffer != nullptr;
    }

    bool Painter::Targets()
    {
        if (colour && targetW == sw && targetH == sh) return true;
        if (colour) SDL_ReleaseGPUTexture(device, colour);
        if (depth) SDL_ReleaseGPUTexture(device, depth);
        if (ground) SDL_ReleaseGPUTexture(device, ground);
        if (objectDist) SDL_ReleaseGPUTexture(device, objectDist);
        colour = depth = ground = objectDist = shown = nullptr;
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.width = uint32_t(sw);
        info.height = uint32_t(sh);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        info.sample_count = SDL_GPU_SAMPLECOUNT_1;
        info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        colour = SDL_CreateGPUTexture(device, &info);
        info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
        info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ground = SDL_CreateGPUTexture(device, &info);
        objectDist = SDL_CreateGPUTexture(device, &info);
        info.format = SDL_GPUTextureFormat(depthFormat);
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        depth = SDL_CreateGPUTexture(device, &info);
        if (!colour || !depth || !ground || !objectDist) return false;
        targetW = sw; targetH = sh;
        return true;
    }

    SDL_GPUCommandBuffer* Painter::Frame()
    {
        if (!frame) frame = SDL_AcquireGPUCommandBuffer(device);
        return frame;
    }

    bool Painter::Upload()
    {
        const uint32_t storage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        Store& immediateBuf = layerBuf[LayerCount];
        if (!Ensure(matBuf, mats.size() * sizeof(Material), storage) ||
            !Ensure(rgbaBuf, rgba.size() * 4, storage) ||
            !Ensure(bytesBuf, bytes.size() * 4, storage) ||
            !Ensure(levelsBuf, levels.size() * 4, storage) ||
            !Ensure(shadeBuf, std::max<size_t>(shade.size(), 1) * 4, storage) ||
            !Ensure(immediateBuf, verts.size() * sizeof(Vert), SDL_GPU_BUFFERUSAGE_VERTEX))
            return false;
        for (int l = 0; l < LayerCount; l++)
        {
            const SDL_GPUBuffer* had = layerBuf[l].buffer;
            if (!Ensure(layerBuf[l], layerVerts[l].size() * sizeof(Vert), SDL_GPU_BUFFERUSAGE_VERTEX)) return false;
            if (layerBuf[l].buffer != had) layerDirty[l] = true;
        }
        // what's new: the pictures not yet on the GPU, the layers made again, step 1's vertices (or the sky)
        struct Part { Store* store; const void* data; size_t from, to; };
        std::vector<Part> parts;
        auto add = [&](Store& s, const void* data, size_t bytesNow, bool all) {
            if (s.sent > bytesNow) s.sent = bytesNow;           // (the Dynamic layer's pictures dropped)
            const size_t from = all ? 0 : s.sent;
            if (bytesNow > from) parts.push_back({ &s, data, from, bytesNow });
        };
        add(matBuf, mats.data(), mats.size() * sizeof(Material), false);
        add(rgbaBuf, rgba.data(), rgba.size() * 4, false);
        add(bytesBuf, bytes.data(), bytes.size() * 4, false);
        add(levelsBuf, levels.data(), levels.size() * 4, false);
        if (shadeDirty || shadeBuf.sent == 0) { add(shadeBuf, shade.data(), shade.size() * 4, true); shadeDirty = false; }
        for (int l = 0; l < LayerCount; l++)
            if (layerDirty[l]) { add(layerBuf[l], layerVerts[l].data(), layerVerts[l].size() * sizeof(Vert), true); layerDirty[l] = false; }
        add(immediateBuf, verts.data(), verts.size() * sizeof(Vert), true);
        size_t total = 0;
        for (const Part& p : parts) total += p.to - p.from;
        if (total == 0) return true;
        if (total > uploadSize || !upload)
        {
            if (upload) SDL_ReleaseGPUTransferBuffer(device, upload);
            SDL_GPUTransferBufferCreateInfo t{};
            t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            t.size = uint32_t(std::max<size_t>(total, 1 << 16));
            upload = SDL_CreateGPUTransferBuffer(device, &t);
            uploadSize = upload ? t.size : 0;
            if (!upload) return false;
        }
        auto* mapped = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device, upload, true));
        if (!mapped) return false;
        size_t at = 0;
        for (const Part& p : parts) { std::memcpy(mapped + at, static_cast<const uint8_t*>(p.data) + p.from, p.to - p.from); at += p.to - p.from; }
        SDL_UnmapGPUTransferBuffer(device, upload);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(Frame());
        at = 0;
        for (const Part& p : parts)
        {
            SDL_GPUTransferBufferLocation src{ upload, uint32_t(at) };
            SDL_GPUBufferRegion dst{ p.store->buffer, uint32_t(p.from), uint32_t(p.to - p.from) };
            SDL_UploadToGPUBuffer(copy, &src, &dst, false);
            at += p.to - p.from;
            p.store->sent = p.to;
        }
        SDL_EndGPUCopyPass(copy);
        if (Timing() && total > 4096) SDL_Log("Walk about GPU: %zu KB sent", total / 1024);
        return true;
    }

    bool Painter::Draw(int w_, int h_, int super_)
    {
        if (!device || broken) return false;
        const uint64_t t0 = SDL_GetTicksNS();
        w = std::max(1, w_); h = std::max(1, h_); super = std::clamp(super_, 1, 4);
        sw = w * super; sh = h * super;
        // the layers made again: their groups one after another
        for (int l = 0; l < LayerCount; l++)
        {
            if (!layerDirty[l]) continue;
            layerVerts[l].clear();
            for (int g = 0; g < GroupCount; g++)
            {
                groupStart[l][g] = uint32_t(layerVerts[l].size());
                layerVerts[l].insert(layerVerts[l].end(), groupVerts[l][g].begin(), groupVerts[l][g].end());
            }
            groupStart[l][GroupCount] = uint32_t(layerVerts[l].size());
        }
        if (!immediate)
        {
            // the sky: one triangle over the picture
            verts.clear();
            for (const auto& k : { std::pair{ -1.f, -1.f }, std::pair{ 3.f, -1.f }, std::pair{ -1.f, 3.f } })
            {
                Vert v{};
                v.pos[0] = k.first; v.pos[1] = k.second; v.pos[3] = 1;
                v.mat = SkyMat;
                verts.push_back(v);
            }
        }
        if (!Targets()) return Fail("making the picture");
        if (!Frame()) return Fail("starting the commands");
        if (!Upload()) return Fail("sending the scene");

        // the camera: its axes and lens, where the triangles are left out
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        const double focal = sw * 0.5 / std::tan(cam.fov * Pi / 180.0 * 0.5);
        const double yaw = cam.yaw * Pi / 180.0;
        const float lensData[24] = {
            float(cam.x), float(cam.y), float(cam.z), float(alpha),
            float(r[0]), float(r[1]), float(r[2]), float(focal / (sw * 0.5)),
            float(u[0]), float(u[1]), float(u[2]), float(focal / (sh * 0.5)),
            float(f[0]), float(f[1]), float(f[2]), Near,
            float(cullX), float(cullY), float(reach), cull ? 1.f : 0.f,
            float(std::cos(yaw)), float(std::sin(yaw)), 0.f, 0.f,      // (the objects' order: the camera's turn)
        };
        struct { float horizon; uint32_t top, bottom, pad; } skyData{ float(sh * 0.5 - focal * std::tan(cam.pitch * Pi / 180.0)), skyTop, skyHorizon,
                                                                       uint32_t(std::clamp(anisotropy, 1, 16)) };

        // the first pass: the sky, the ground and the shadows, by depth; the ground's depth kept in `ground` too
        SDL_GPUColorTargetInfo cts[2]{};
        cts[0].texture = colour;
        cts[0].clear_color = { 0, 0, 0, 1 };
        cts[0].load_op = SDL_GPU_LOADOP_CLEAR;
        cts[0].store_op = SDL_GPU_STOREOP_STORE;
        cts[0].cycle = true;
        cts[1].texture = ground;
        cts[1].clear_color = { 0, 0, 0, 0 };
        cts[1].load_op = SDL_GPU_LOADOP_CLEAR;
        cts[1].store_op = SDL_GPU_STOREOP_STORE;
        cts[1].cycle = true;
        SDL_GPUDepthStencilTargetInfo dt{};
        dt.texture = depth;
        dt.clear_depth = 0;     // (nothing drawn: the software's 0)
        dt.load_op = SDL_GPU_LOADOP_CLEAR;
        dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
        dt.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
        dt.clear_stencil = 0;
        dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        dt.cycle = true;
        SDL_PushGPUVertexUniformData(frame, 0, lensData, sizeof lensData);
        SDL_PushGPUFragmentUniformData(frame, 0, &skyData, sizeof skyData);
        SDL_GPUBuffer* stores[5] = { matBuf.buffer, rgbaBuf.buffer, bytesBuf.buffer, levelsBuf.buffer, shadeBuf.buffer };
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(frame, cts, 2, &dt);
        SDL_BindGPUFragmentStorageBuffers(pass, 0, stores, 5);
        SDL_SetGPUStencilReference(pass, 0);
        Pipe bound = PipeCount;
        SDL_GPUBuffer* boundBuffer = nullptr;
        auto draw = [&](SDL_GPUBuffer* buffer, Pipe pipe, uint32_t first, uint32_t count) {
            if (count == 0) return;
            if (pipe != bound) { SDL_BindGPUGraphicsPipeline(pass, pipes[pipe]); bound = pipe; }
            if (buffer != boundBuffer)
            {
                SDL_GPUBufferBinding vbind{ buffer, 0 };
                SDL_BindGPUVertexBuffers(pass, 0, &vbind, 1);
                boundBuffer = buffer;
            }
            SDL_DrawGPUPrimitives(pass, count, 1, first, 0);
        };
        // the view's sides, as the vertex shader's projection (right.w * x, up.w * y within z; z past Near)
        Frustum view{};
        view.eye[0] = cam.x; view.eye[1] = cam.y; view.eye[2] = cam.z;
        for (int k = 0; k < 3; k++)
        {
            view.n[0][k] = f[k];
            view.n[1][k] = f[k] - r[k] * focal / (sw * 0.5);
            view.n[2][k] = f[k] + r[k] * focal / (sw * 0.5);
            view.n[3][k] = f[k] - u[k] * focal / (sh * 0.5);
            view.n[4][k] = f[k] + u[k] * focal / (sh * 0.5);
        }
        view.d[0] = -double(Near);
        // (WOWENGINE_WALK_NOCULL: all of it drawn, to compare)
        static const bool drawAll = std::getenv("WOWENGINE_WALK_NOCULL") != nullptr;
        // each pass's draws: step 1's runs of that pass in order, or the layers' groups of it
        size_t triangles = 0, calls = 0;
        auto drawPass = [&](bool objects) {
            if (immediate)
            {
                uint32_t first = 0;
                for (const auto& [pipe, count] : runs)
                {
                    if (ObjectPipe(pipe) == objects) { draw(layerBuf[LayerCount].buffer, pipe, first, count); triangles += count / 3; }
                    first += count;
                }
                return;
            }
            if (!objects) draw(layerBuf[LayerCount].buffer, SkyPipe, 0, 3);
            for (int g = 0; g < GroupCount; g++)
            {
                const bool objectGroup = g == ObjSolid || g == Faces || g == HalfGroup;
                if (objectGroup != objects) continue;
                for (int l = 0; l < LayerCount; l++)
                {
                    if (!layerMade[l]) continue;
                    const Pipe pipe = g == HalfGroup ? ObjHalf : g == Shadows ? ShadowPipe : objectGroup ? ObjOpaque : Opaque;
                    // the runs in view, those next to each other drawn together
                    uint32_t first = 0, count = 0;
                    auto flush = [&] {
                        if (count == 0) return;
                        draw(layerBuf[l].buffer, pipe, groupStart[l][g] + first, count);
                        triangles += count / 3;
                        calls++;
                        count = 0;
                    };
                    for (const Chunk& c : chunks[l][g])
                    {
                        if (!drawAll && !Seen(c, view)) { flush(); continue; }
                        if (count == 0) first = c.first;
                        count += c.count;
                    }
                    flush();
                }
            }
        };
        drawPass(false);
        SDL_EndGPURenderPass(pass);
        // the second pass: the objects, over the ground's depth, each over another by the battle's order (their
        // order values the depth, from 0 again)
        SDL_GPUColorTargetInfo objects[2]{};
        objects[0].texture = colour;
        objects[0].load_op = SDL_GPU_LOADOP_LOAD;
        objects[0].store_op = SDL_GPU_STOREOP_STORE;
        objects[1].texture = objectDist;
        objects[1].clear_color = { 0, 0, 0, 0 };
        objects[1].load_op = SDL_GPU_LOADOP_CLEAR;
        objects[1].store_op = SDL_GPU_STOREOP_STORE;
        objects[1].cycle = true;
        dt.cycle = false;
        pass = SDL_BeginGPURenderPass(frame, objects, 2, &dt);
        SDL_BindGPUFragmentStorageBuffers(pass, 0, stores, 5);
        SDL_GPUTextureSamplerBinding groundBind{ ground, groundSampler };
        SDL_BindGPUFragmentSamplers(pass, 0, &groundBind, 1);
        bound = PipeCount;
        boundBuffer = nullptr;
        drawPass(true);
        SDL_EndGPURenderPass(pass);
        shown = colour;
        shownSuper = super;
        if (!fx.Empty() && !FxDraw()) fxBroken = true;
        fx = {};
        sceneDrawn = true;
        if (Timing()) SDL_Log("Walk about GPU: %zu triangles in %zu draws, the commands %.1f ms (the scene made in %.1f ms)", triangles,
                              calls, (SDL_GetTicksNS() - t0) / 1e6, immediate && begun ? (t0 - begun) / 1e6 : 0.0);
        return true;
    }

    // --- the effects ([Modern] "3D effects", shaders/Fx3D.hlsl) ---

    namespace
    {
        // (as Fx3D.hlsl's) SDL_GPU binds 4 KB of a uniform block at most: what's past it reads as nothing, so the
        // shapes go FxBatch a draw, and the lights and hot air are no more than fit one block
        constexpr int FxLights = 48, FxHazes = 32, FxBatch = 63, FxItems = 1024;
        constexpr size_t FxBlock = 4096;
    }

    bool Painter::FxInit()
    {
        if (fxScene && fxQuad) return true;
        if (fxBroken) return false;
        using namespace shaders;
        const bool spirv = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) != 0;
        auto shader = [&](const unsigned char* sp, size_t spSize, const unsigned char* dx, size_t dxSize, bool vertex,
                          uint32_t samplers, uint32_t uniforms) -> SDL_GPUShader* {
            SDL_GPUShaderCreateInfo info{};
            info.code = spirv ? sp : dx;
            info.code_size = spirv ? spSize : dxSize;
            info.entrypoint = vertex ? "VsMain" : "PsMain";
            info.format = spirv ? SDL_GPU_SHADERFORMAT_SPIRV : SDL_GPU_SHADERFORMAT_DXIL;
            info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
            info.num_samplers = samplers;
            info.num_uniform_buffers = uniforms;
            return SDL_CreateGPUShader(device, &info);
        };
#define FX_SHADER(name, vertex, samplers, uniforms) shader(name##Spirv, sizeof name##Spirv, name##Dxil, sizeof name##Dxil, vertex, samplers, uniforms)
        SDL_GPUShader* sv = FX_SHADER(FxSceneVertex, true, 0, 0);
        SDL_GPUShader* sf = FX_SHADER(FxSceneFragment, false, 3, 1);
        SDL_GPUShader* qv = FX_SHADER(FxQuadVertex, true, 0, 1);
        SDL_GPUShader* qf = FX_SHADER(FxQuadFragment, false, 2, 1);
#undef FX_SHADER
        auto pipeline = [&](SDL_GPUShader* vs, SDL_GPUShader* fs, bool blend) -> SDL_GPUGraphicsPipeline* {
            if (!vs || !fs) return nullptr;
            SDL_GPUColorTargetDescription ct{};
            ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            if (blend)
            {
                // premultiplied: the light added, what's under covered by the alpha
                ct.blend_state.enable_blend = true;
                ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            }
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vs;
            info.fragment_shader = fs;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = &ct;
            info.target_info.num_color_targets = 1;
            return SDL_CreateGPUGraphicsPipeline(device, &info);
        };
        fxScene = pipeline(sv, sf, false);
        fxQuad = pipeline(qv, qf, true);
        for (SDL_GPUShader* s : { sv, sf, qv, qf }) if (s) SDL_ReleaseGPUShader(device, s);
        if (fxScene && fxQuad) return true;
        SDL_Log("Walk about GPU: the effects couldn't be made (%s); drawn without them", SDL_GetError());
        return false;
    }

    bool Painter::FxDraw()
    {
        if (fxBroken || !FxInit()) return false;
        if (!fxColour || fxW != w || fxH != h)
        {
            if (fxColour) SDL_ReleaseGPUTexture(device, fxColour);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = uint32_t(w);
            info.height = uint32_t(h);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            fxColour = SDL_CreateGPUTexture(device, &info);
            fxW = w; fxH = h;
            if (!fxColour) return false;
        }

        // the camera in the picture's own pixels, and a point of the world put there
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        const double focal = w * 0.5 / std::tan(cam.fov * Pi / 180.0 * 0.5);
        const float frameData[16] = {
            float(cam.x), float(cam.y), float(cam.z), float(std::fmod(fx.time, 600.0)),
            float(r[0]), float(r[1]), float(r[2]), float(focal),
            float(u[0]), float(u[1]), float(u[2]), float(w),
            float(f[0]), float(f[1]), float(f[2]), float(h),
        };
        auto view = [&](const float* p, double out[3]) {
            const double d[3] = { p[0] - cam.x, p[1] - cam.y, p[2] - cam.z };
            out[0] = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
            out[1] = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
            out[2] = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        };
        // a line on the screen (x, y, distance, radius at each end), cut at the near plane; false if none of it shows
        auto line = [&](const float* a, const float* b, float ra, float rb, float margin, float* out) {
            double va[3], vb[3];
            view(a, va); view(b, vb);
            const double near = Near;
            if (va[2] < near && vb[2] < near) return false;
            auto cut = [&](double* behind, const double* ahead) {
                const double t = (near - behind[2]) / (ahead[2] - behind[2]);
                for (int k = 0; k < 3; k++) behind[k] += (ahead[k] - behind[k]) * t;
            };
            if (va[2] < near) cut(va, vb);
            if (vb[2] < near) cut(vb, va);
            const double* v[2] = { va, vb };
            const float radius[2] = { ra, rb };
            for (int k = 0; k < 2; k++)
            {
                out[k * 4] = float(w * 0.5 + focal * v[k][0] / v[k][2]);
                out[k * 4 + 1] = float(h * 0.5 - focal * v[k][1] / v[k][2]);
                out[k * 4 + 2] = float(v[k][2]);
                out[k * 4 + 3] = float(std::min(focal * radius[k] / v[k][2], double(h) * 0.6));
            }
            const float reachOut = std::max(out[3], out[7]) * margin + 4;
            return std::max(out[0], out[4]) > -reachOut && std::min(out[0], out[4]) < w + reachOut &&
                   std::max(out[1], out[5]) > -reachOut && std::min(out[1], out[5]) < h + reachOut;
        };

        struct SceneData { float frame[16]; float counts[4]; float lights[FxLights * 12]; float haze[FxHazes * 12]; };
        struct QuadData { float frame[16]; float items[FxBatch * 16]; };
        static_assert(sizeof(SceneData) <= FxBlock && sizeof(QuadData) <= FxBlock);
        auto scene = std::make_unique<SceneData>();
        std::vector<std::array<float, 16>> shapes;
        auto quads = std::make_unique<QuadData>();
        std::memset(scene.get(), 0, sizeof(SceneData));
        std::memcpy(scene->frame, frameData, sizeof frameData);
        std::memcpy(quads->frame, frameData, sizeof frameData);
        int lightCount = 0, hazeCount = 0, itemCount = 0;
        for (const FxLight& l : fx.lights)
        {
            if (lightCount >= FxLights) break;
            double va[3], vb[3];
            view(l.a, va); view(l.b, vb);
            if (va[2] < -l.reach && vb[2] < -l.reach) continue;       // (all behind)
            const float row[12] = { l.a[0], l.a[1], l.a[2], l.reach, l.b[0], l.b[1], l.b[2], l.strength, l.rgb[0], l.rgb[1], l.rgb[2], 0 };
            std::memcpy(&scene->lights[lightCount++ * 12], row, sizeof row);
        }
        for (const FxHaze& z : fx.haze)
        {
            if (hazeCount >= FxHazes) break;
            float row[12] = {};
            if (!line(z.a, z.b, z.radius, z.radius, 2.0f, row)) continue;
            row[8] = z.strength; row[9] = z.age; row[10] = z.seed;
            std::memcpy(&scene->haze[hazeCount++ * 12], row, sizeof row);
        }
        scene->counts[0] = float(lightCount);
        scene->counts[1] = float(hazeCount);
        for (const Fx& e : fx.items)
        {
            if (itemCount >= FxItems) break;
            float row[16] = {};
            if (!line(e.a, e.b, e.ra, e.rb, 3.5f, row)) continue;
            const float len = std::sqrt((e.b[0] - e.a[0]) * (e.b[0] - e.a[0]) + (e.b[1] - e.a[1]) * (e.b[1] - e.a[1]) + (e.b[2] - e.a[2]) * (e.b[2] - e.a[2]));
            const float rest[8] = { e.rgb[0], e.rgb[1], e.rgb[2], e.strength, float(e.kind), e.age, e.seed, len };
            std::memcpy(row + 8, rest, sizeof rest);
            std::array<float, 16> shape;
            std::memcpy(shape.data(), row, sizeof row);
            shapes.push_back(shape);
            itemCount++;
        }

        SDL_GPUColorTargetInfo ct{};
        ct.texture = fxColour;
        ct.load_op = SDL_GPU_LOADOP_DONT_CARE;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        ct.cycle = true;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(frame, &ct, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(pass, fxScene);
        const SDL_GPUTextureSamplerBinding sceneBinds[3] = { { colour, linear }, { ground, groundSampler }, { objectDist, groundSampler } };
        SDL_BindGPUFragmentSamplers(pass, 0, sceneBinds, 3);
        SDL_PushGPUFragmentUniformData(frame, 0, scene.get(), sizeof(SceneData));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        if (itemCount > 0)
        {
            SDL_BindGPUGraphicsPipeline(pass, fxQuad);
            SDL_BindGPUFragmentSamplers(pass, 0, sceneBinds + 1, 2);
            for (int from = 0; from < itemCount; from += FxBatch)     // (in their order, so the blending's kept)
            {
                const int n = std::min(FxBatch, itemCount - from);
                std::memcpy(quads->items, shapes[size_t(from)].data(), size_t(n) * 16 * sizeof(float));
                SDL_PushGPUVertexUniformData(frame, 0, quads.get(), sizeof(QuadData));
                SDL_PushGPUFragmentUniformData(frame, 0, quads.get(), sizeof(QuadData));
                SDL_DrawGPUPrimitives(pass, 6, uint32_t(n), 0, 0);
            }
        }
        SDL_EndGPURenderPass(pass);
        shown = fxColour;
        shownSuper = 1;
        return true;
    }

    bool Painter::ReadBack(uint32_t* out)
    {
        if (!frame || !sceneDrawn) return false;
        // (the effects' picture is already the asked size)
        const int super = shownSuper, sw = w * super, sh = h * super;
        const size_t need = size_t(sw) * size_t(sh) * 4;
        if (downloadSize < need)
        {
            if (download) SDL_ReleaseGPUTransferBuffer(device, download);
            SDL_GPUTransferBufferCreateInfo t{};
            t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
            t.size = uint32_t(need);
            download = SDL_CreateGPUTransferBuffer(device, &t);
            downloadSize = download ? need : 0;
            if (!download) return Fail("making the read back");
        }
        const uint64_t t0 = SDL_GetTicksNS();
        SDL_GPUCopyPass* back = SDL_BeginGPUCopyPass(frame);
        SDL_GPUTextureRegion region{};
        region.texture = shown;
        region.w = uint32_t(sw); region.h = uint32_t(sh); region.d = 1;
        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = download;
        SDL_DownloadFromGPUTexture(back, &region, &dst);
        SDL_EndGPUCopyPass(back);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(frame);
        frame = nullptr;
        sceneDrawn = false;
        if (!fence) return Fail("drawing");
        SDL_WaitForGPUFences(device, true, &fence, 1);
        SDL_ReleaseGPUFence(device, fence);
        const uint64_t t1 = SDL_GetTicksNS();

        const auto* px = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(device, download, false));
        if (!px) return Fail("reading the picture back");
        // averaged down as Target::Resolve does (R, G, B, A bytes to 0xFFRRGGBB)
        const int n = super * super;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                uint32_t acc[3] = { 0, 0, 0 };
                for (int j = 0; j < super; j++)
                    for (int i = 0; i < super; i++)
                    {
                        const uint8_t* p = px + (size_t(y * super + j) * size_t(sw) + size_t(x * super + i)) * 4;
                        acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2];
                    }
                out[size_t(y) * size_t(w) + size_t(x)] = 0xFF000000u | (acc[0] / uint32_t(n)) << 16 | (acc[1] / uint32_t(n)) << 8 | (acc[2] / uint32_t(n));
            }
        SDL_UnmapGPUTransferBuffer(device, download);
        if (Timing()) SDL_Log("Walk about GPU: the GPU %.1f ms, read back %.1f ms", (t1 - t0) / 1e6, (SDL_GetTicksNS() - t1) / 1e6);
        return true;
    }

    // --- the window ---

    bool Painter::Attach(SDL_Window* win)
    {
        if (!device || broken || window) return window == win;
        if (!SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER))
        {
            SDL_Log("Walk about GPU: no B8G8R8A8 textures here; the window stays SDL_Renderer's");
            return false;
        }
        if (!SDL_ClaimWindowForGPUDevice(device, win)) { SDL_Log("Walk about GPU: the window couldn't be given to the GPU (%s)", SDL_GetError()); return false; }
        window = win;
        SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
        SDL_SetGPUAllowedFramesInFlight(device, 3);     // (one more queued: a frame made slowly is covered by those waiting)

        using namespace shaders;
        const SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(device);
        const bool spirv = (have & SDL_GPU_SHADERFORMAT_SPIRV) != 0;
        auto shader = [&](bool vertex) -> SDL_GPUShader* {
            SDL_GPUShaderCreateInfo info{};
            info.code = vertex ? (spirv ? CompositeVertexSpirv : CompositeVertexDxil) : (spirv ? CompositeFragmentSpirv : CompositeFragmentDxil);
            info.code_size = vertex ? (spirv ? sizeof CompositeVertexSpirv : sizeof CompositeVertexDxil) : (spirv ? sizeof CompositeFragmentSpirv : sizeof CompositeFragmentDxil);
            info.entrypoint = vertex ? "VsMain" : "PsMain";
            info.format = spirv ? SDL_GPU_SHADERFORMAT_SPIRV : SDL_GPU_SHADERFORMAT_DXIL;
            info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
            info.num_samplers = vertex ? 0 : 2;
            info.num_uniform_buffers = vertex ? 0 : 1;
            return SDL_CreateGPUShader(device, &info);
        };
        SDL_GPUShader* vs = shader(true);
        SDL_GPUShader* fs = shader(false);
        compositeFormat = SDL_GetGPUSwapchainTextureFormat(device, window);
        if (vs && fs)
        {
            SDL_GPUColorTargetDescription ct{};
            ct.format = SDL_GPUTextureFormat(compositeFormat);
            SDL_GPUGraphicsPipelineCreateInfo info{};
            info.vertex_shader = vs;
            info.fragment_shader = fs;
            info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            info.target_info.color_target_descriptions = &ct;
            info.target_info.num_color_targets = 1;
            composite = SDL_CreateGPUGraphicsPipeline(device, &info);
        }
        if (vs) SDL_ReleaseGPUShader(device, vs);
        if (fs) SDL_ReleaseGPUShader(device, fs);
        SDL_GPUSamplerCreateInfo si{};
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        nearest = SDL_CreateGPUSampler(device, &si);
        if (!composite || !nearest)
        {
            SDL_Log("Walk about GPU: the window's drawing couldn't be made (%s)", SDL_GetError());
            SDL_ReleaseWindowFromGPUDevice(device, window);
            window = nullptr;
            return false;
        }
        SDL_Log("Walk about GPU: the window shown through %s", SDL_GetGPUDeviceDriver(device));
        return true;
    }

    bool Painter::Present(const uint32_t* pixels, int cw, int ch, bool stretch)
    {
        if (!window || !device) return false;
        SDL_GPUCommandBuffer* cmd = Frame();
        if (!cmd) return false;
        if (!canvasTex || canvasW != cw || canvasH != ch)
        {
            if (canvasTex) SDL_ReleaseGPUTexture(device, canvasTex);
            if (canvasUpload) SDL_ReleaseGPUTransferBuffer(device, canvasUpload);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
            info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = uint32_t(cw); info.height = uint32_t(ch);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            canvasTex = SDL_CreateGPUTexture(device, &info);
            SDL_GPUTransferBufferCreateInfo t{};
            t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            t.size = uint32_t(size_t(cw) * size_t(ch) * 4);
            canvasUpload = SDL_CreateGPUTransferBuffer(device, &t);
            canvasW = cw; canvasH = ch;
            if (!canvasTex || !canvasUpload)
            {
                SDL_SubmitGPUCommandBuffer(cmd);
                frame = nullptr;
                return Fail("making the window's picture");
            }
        }
        // the canvas sent
        if (void* mapped = SDL_MapGPUTransferBuffer(device, canvasUpload, true))
        {
            std::memcpy(mapped, pixels, size_t(cw) * size_t(ch) * 4);
            SDL_UnmapGPUTransferBuffer(device, canvasUpload);
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = canvasUpload;
            SDL_GPUTextureRegion dst{};
            dst.texture = canvasTex;
            dst.w = uint32_t(cw); dst.h = uint32_t(ch); dst.d = 1;
            SDL_UploadToGPUTexture(copy, &src, &dst, true);
            SDL_EndGPUCopyPass(copy);
        }
        SDL_GPUTexture* swap = nullptr;
        uint32_t ow = 0, oh = 0;
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swap, &ow, &oh) || !swap)
        {
            // (minimised: nothing to show)
            SDL_SubmitGPUCommandBuffer(cmd);
            frame = nullptr;
            sceneDrawn = false;
            return true;
        }
        SDL_GPUColorTargetInfo ct{};
        ct.texture = swap;
        ct.clear_color = { 0, 0, 0, 1 };
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        // letterboxed, or stretched over it all (as SDL_Renderer's logical presentation)
        float vx = 0, vy = 0, vw = float(ow), vh = float(oh);
        if (!stretch)
        {
            const float scale = std::min(float(ow) / float(cw), float(oh) / float(ch));
            vw = float(cw) * scale; vh = float(ch) * scale;
            vx = (float(ow) - vw) * 0.5f; vy = (float(oh) - vh) * 0.5f;
        }
        SDL_GPUViewport vp{ vx, vy, vw, vh, 0, 1 };
        SDL_SetGPUViewport(pass, &vp);
        SDL_BindGPUGraphicsPipeline(pass, composite);
        // the canvas sharp when it goes into the window a whole number of times, smoothed when not (as Video's)
        const bool whole = (ow == uint32_t(cw) && oh == uint32_t(ch)) ||
            (ow >= uint32_t(cw) && oh >= uint32_t(ch) && ow % uint32_t(cw) == 0 && oh % uint32_t(ch) == 0 && ow / uint32_t(cw) == oh / uint32_t(ch));
        SDL_GPUTextureSamplerBinding binds[2] = { { canvasTex, whole ? nearest : linear }, { sceneDrawn ? shown : canvasTex, linear } };
        SDL_BindGPUFragmentSamplers(pass, 0, binds, 2);
        struct { float w, h; uint32_t hasScene, key; } show{ float(cw), float(ch), sceneDrawn ? 1u : 0u, Key };
        SDL_PushGPUFragmentUniformData(cmd, 0, &show, sizeof show);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
        if (sceneDrawn && shots < 240 && std::getenv("WOWENGINE_GPU_SHOTS")) { Shot(cmd, cw, ch, whole); return true; }
        SDL_SubmitGPUCommandBuffer(cmd);
        frame = nullptr;
        sceneDrawn = false;
        return true;
    }

    void Painter::Shot(SDL_GPUCommandBuffer* cmd, int cw, int ch, bool whole)
    {
        // the same picture drawn again into a texture of the canvas's size, read back and saved
        if (!shotTex || shotW != cw || shotH != ch)
        {
            if (shotTex) SDL_ReleaseGPUTexture(device, shotTex);
            if (shotDownload) SDL_ReleaseGPUTransferBuffer(device, shotDownload);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPUTextureFormat(compositeFormat);
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            info.width = uint32_t(cw); info.height = uint32_t(ch);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            shotTex = SDL_CreateGPUTexture(device, &info);
            SDL_GPUTransferBufferCreateInfo t{};
            t.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
            t.size = uint32_t(size_t(cw) * size_t(ch) * 4);
            shotDownload = SDL_CreateGPUTransferBuffer(device, &t);
            shotW = cw; shotH = ch;
        }
        if (shotTex && shotDownload)
        {
            SDL_GPUColorTargetInfo ct{};
            ct.texture = shotTex;
            ct.load_op = SDL_GPU_LOADOP_CLEAR;
            ct.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
            SDL_BindGPUGraphicsPipeline(pass, composite);
            SDL_GPUTextureSamplerBinding binds[2] = { { canvasTex, whole ? nearest : linear }, { shown, linear } };
            SDL_BindGPUFragmentSamplers(pass, 0, binds, 2);
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            SDL_EndGPURenderPass(pass);
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureRegion region{};
            region.texture = shotTex;
            region.w = uint32_t(cw); region.h = uint32_t(ch); region.d = 1;
            SDL_GPUTextureTransferInfo dst{};
            dst.transfer_buffer = shotDownload;
            SDL_DownloadFromGPUTexture(copy, &region, &dst);
            SDL_EndGPUCopyPass(copy);
        }
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        frame = nullptr;
        sceneDrawn = false;
        if (!fence || !shotTex || !shotDownload) return;
        SDL_WaitForGPUFences(device, true, &fence, 1);
        SDL_ReleaseGPUFence(device, fence);
        if (const auto* px = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(device, shotDownload, false)))
        {
            // (B, G, R, A bytes: the swapchain's usual order; R, G, B, A swapped round)
            const bool rgba = compositeFormat == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            std::vector<uint32_t> pic(size_t(cw) * size_t(ch));
            for (size_t i = 0; i < pic.size(); i++)
            {
                const uint8_t* p = px + i * 4;
                pic[i] = 0xFF000000u | uint32_t(rgba ? p[0] : p[2]) << 16 | uint32_t(p[1]) << 8 | uint32_t(rgba ? p[2] : p[0]);
            }
            SDL_UnmapGPUTransferBuffer(device, shotDownload);
            char name[32];
            std::snprintf(name, sizeof name, "/%06d.bmp", shots++);
            WriteBmp(std::string(std::getenv("WOWENGINE_GPU_SHOTS")) + name, pic.data(), cw, ch);
        }
    }
}
