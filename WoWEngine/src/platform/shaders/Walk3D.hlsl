// MODERN (V034-PLAN.md 4.3, the GPU's drawing): Walk about's 3D view drawn through SDL_GPU, the same scene
// core/Raster3D.cpp draws in software, texel for texel. Compiled by tools/build_shaders.py (DXC) into SPIR-V (Vulkan)
// and DXIL (D3D12), kept as bytes in Walk3DShaders.h, so a build needs no shader compiler.
//
// No samplers in the scene: the pictures sit in storage buffers and each pixel takes its four texels by hand, as
// Sample() does (the coverage test, the 8-bit atlases coloured through a shade table's two levels, the box a face's
// texels keep to), so the picture matches the software one. Depth is the software's own: 1 / (distance - bias),
// larger nearer.
//
// (step 2) The scene is kept on the GPU in the world's own units and the camera comes each frame: a vertex has where
// it was at the battle's last update and the one before, drawn between them (the frame's place between updates); a
// standing picture's corners are its point and its corner's offset along the camera's right and up, so it turns to
// face the camera here; each triangle is left out past the software's reach from the camera, by a point of its own.
//
// COMPOSITE: the picture shown in the window, the game's canvas over the 3D view, which shows where the canvas has
// the key colour.
//
// (the owner: "the ones further from the camera should be drawn before the ones closer ... same with units") two
// passes, as core/Raster3D.h's Order: the ground's (the sky, the ground, the shadows: by depth, and the depth kept
// in a second target too, Ground) and the objects' (OBJECTS: the buildings, units, trees and effects). An object's
// pixel goes where the ground's nearer than it, and its depth is its order value: its band (the battle's key, as the
// vertex shader works it out from the camera's turn) and its own depth within that, so a nearer object by the
// battle's order is over a further one whatever their meshes' depths, and an object's faces still hide its own.

#define SKY 0xFFFFFFFFu

struct Material
{
    uint mode;          // 0 a flat colour, 1 a picture (0xAARRGGBB), 2 an 8-bit picture through a shade table
    uint base;          // where its texels start (in Rgba's words, or Bytes' bytes)
    int width;          // its rows' width
    int height;         // its rows (1) / the byte count (2)
    uint flags;         // 1 edges clamped, 2 see-through half, 4 wrapped (2), 8 colour 0 see-through (2), 16 shaded (1), 64 a shadow (2)
    uint levels;        // (2) its shade table's first colour in Levels
    int levelCount;
    uint tint;          // half its own colour and half this when not 0; mode 0's colour
    int u0, v0, u1, v1; // (2) the texels' box
    int shadeW, shadeH; // (16) the shade map's size (Shade), and texel u's place in it, (u - 0.5) x shadeScale
    float shadeScale;
    uint pad3;
};

#ifdef COMPOSITE
struct VsOut { float4 clip : SV_Position; float2 uv : TEXCOORD0; };

#ifdef VERTEX
VsOut VsMain(uint id : SV_VertexID)
{
    // one triangle over the viewport
    VsOut o;
    const float2 p = float2(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0);
    o.clip = float4(p, 0, 1);
    o.uv = float2((p.x + 1) * 0.5, (1 - p.y) * 0.5);
    return o;
}
#else
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float4> Canvas : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState CanvasSampler : register(s0, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] Texture2D<float4> Scene : register(t1, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] SamplerState SceneSampler : register(s1, space2);
[[vk::binding(0, 3)]] cbuffer Show : register(b0, space3)
{
    float2 canvasSize;
    uint hasScene;
    uint key;           // 0xXXRRGGBB, as the canvas has it
};

float4 PsMain(VsOut i) : SV_Target0
{
    // the canvas's own texel here (sampled at its middle: the texel itself, with either sampler)
    const float2 at = (floor(i.uv * canvasSize) + 0.5) / canvasSize;
    const float4 c = Canvas.Sample(CanvasSampler, at);
    if (hasScene != 0)
    {
        const uint4 b = uint4(round(c * 255.0));       // (B, G, R, X: the canvas's bytes as a B8G8R8A8 texture)
        const uint word = b.a << 24 | b.r << 16 | b.g << 8 | b.b;
        if (word == key) return float4(Scene.Sample(SceneSampler, i.uv).rgb, 1);
        return float4(c.rgb, 1);
    }
    return float4(Canvas.Sample(CanvasSampler, i.uv).rgb, 1);
}
#endif

#else   // the scene

struct VsIn
{
    [[vk::location(0)]] float4 pos : TEXCOORD0;     // where it is at the last update (w 1: already the clip's: the sky)
    [[vk::location(1)]] float4 prev : TEXCOORD1;    // and at the one before
    [[vk::location(2)]] float4 tex : TEXCOORD2;     // u, v, light, depth bias
    [[vk::location(3)]] float4 extra : TEXCOORD3;   // a standing picture's corner (right, up); the triangle's point (x, y)
    [[vk::location(4)]] uint mat : TEXCOORD4;
    [[vk::location(5)]] float4 order : TEXCOORD5;   // an object's: its key's point (x, y), its point's height; w 1 (0: the ground's)
};

struct VsOut
{
    float4 clip : SV_Position;
    float4 tex : TEXCOORD0;         // u, v, light, distance ahead (all four perspective correct)
    float bias : TEXCOORD1;
    nointerpolation uint mat : TEXCOORD2;
    nointerpolation float2 ord : TEXCOORD3;     // an object's band and its point's distance ahead (Raster3D's OrderBand)
};

#ifdef VERTEX
[[vk::binding(0, 1)]] cbuffer Lens : register(b0, space1)
{
    float4 eye;         // the camera (x, y, z), the frame's place between the updates (0 the one before, 1 the last)
    float4 right;       // its axes; w: the lens across
    float4 up;          // w: the lens down
    float4 ahead;       // w: the near plane
    float4 reach;       // x, y on the ground; how far is drawn; 1 to leave out what's further
    float4 turn;        // the camera's turn: cos and sin of its yaw (the objects' order)
};

VsOut VsMain(VsIn i)
{
    VsOut o;
    o.tex = float4(i.tex.xyz, 1);
    o.bias = i.tex.w;
    o.mat = i.mat;
    o.ord = float2(-1, 0);
    if (i.mat == SKY) { o.clip = float4(i.pos.xy, 0, 1); return o; }
    float3 world = lerp(i.prev.xyz, i.pos.xyz, eye.w) + right.xyz * i.extra.x + up.xyz * i.extra.y;
    const float3 d = world - eye.xyz;
    const float x = dot(d, right.xyz), y = dot(d, up.xyz), z = dot(d, ahead.xyz);
    o.clip = float4(right.w * x, up.w * y, z - ahead.w, z);
    o.tex.w = z;
    if (reach.w > 0.5 && distance(i.extra.zw, reach.xy) > reach.z) o.clip = float4(2, 2, 2, 1);    // (all its corners: left out)
    if (i.order.w > 0.5)
    {
        // (Raster3D.h OrderBand: OrderBehind 10240, OrderBandSize 2, OrderBands 6144) its point: extra's (x, y), order's z
        const float key = -((i.order.x - eye.x) * turn.x + (i.order.y - eye.y) * turn.y);
        o.ord.x = clamp(floor((key + 10240.0) / 2.0), 0.0, 6143.0);
        o.ord.y = dot(float3(i.extra.zw, i.order.z) - eye.xyz, ahead.xyz);
    }
    return o;
}
#else
#ifdef OBJECTS
// the ground's depth from the first pass (SDL_GPU: the sampled textures first in the fragment's set, then the buffers)
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float> Ground : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState GroundSampler : register(s0, space2);
[[vk::binding(1, 2)]] StructuredBuffer<Material> Mats : register(t1, space2);
[[vk::binding(2, 2)]] StructuredBuffer<uint> Rgba : register(t2, space2);
[[vk::binding(3, 2)]] StructuredBuffer<uint> Bytes : register(t3, space2);
[[vk::binding(4, 2)]] StructuredBuffer<uint> Levels : register(t4, space2);
[[vk::binding(5, 2)]] StructuredBuffer<uint> Shade : register(t5, space2);     // (16) bytes, 32 as captured
#else
[[vk::binding(0, 2)]] StructuredBuffer<Material> Mats : register(t0, space2);
[[vk::binding(1, 2)]] StructuredBuffer<uint> Rgba : register(t1, space2);
[[vk::binding(2, 2)]] StructuredBuffer<uint> Bytes : register(t2, space2);
[[vk::binding(3, 2)]] StructuredBuffer<uint> Levels : register(t3, space2);
[[vk::binding(4, 2)]] StructuredBuffer<uint> Shade : register(t4, space2);     // (16) bytes, 32 as captured
#endif
[[vk::binding(0, 3)]] cbuffer Sky : register(b0, space3)
{
    float horizon;      // the level ground's horizon's row
    uint skyTop, skyHorizon;
    uint aniso;         // (the owner: anisotropic filtering) at most this many samples along a pixel's footprint; 1 none
};

struct PsOut
{
    float4 colour : SV_Target0;
    // (the ground's pass) its depth, for the objects' pass (Ground); (the objects') theirs, for the effects (Fx3D)
    float ground : SV_Target1;
    float depth : SV_Depth;
};

float3 Channels(uint c) { return float3((c >> 16) & 255, (c >> 8) & 255, c & 255); }
float3 ShadeWord(uint at) { const uint w = Shade[at]; return float3(w & 255, (w >> 8) & 255, (w >> 16) & 255); }

uint ByteAt(uint at) { return (Bytes[at >> 2] >> ((at & 3) * 8)) & 255; }

// the colour's channels to 0-255 integers (lround), the tint's half added
float3 Finish(float3 acc, uint tint)
{
    uint3 c = uint3(floor(acc + 0.5));
    if (tint != 0) c = (c >> 1) + (uint3((tint >> 16) & 255, (tint >> 8) & 255, tint & 255) >> 1);
    return float3(c) / 255.0;
}

// one sample of a picture at texel (u, v): its four texels' colours and coverage added in by their weights (Sample())
void Taps(Material m, float u, float v, int la, int lb, float lf, inout float3 acc, inout float cover)
{
    if (m.mode == 1)
    {
        const float fu = u - 0.5, fv = v - 0.5;
        const int x0 = int(floor(fu)), y0 = int(floor(fv));
        const float ax = fu - x0, ay = fv - y0;
        [unroll] for (int k = 0; k < 4; k++)
        {
            int x = x0 + (k & 1), y = y0 + (k >> 1);
            const float wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
            if (m.flags & 1) { x = clamp(x, 0, m.width - 1); y = clamp(y, 0, m.height - 1); }
            else if (x < 0 || y < 0 || x >= m.width || y >= m.height) continue;
            const uint c = Rgba[m.base + uint(y) * uint(m.width) + uint(x)];
            if ((c >> 24) == 0) continue;
            acc += wgt * Channels(c);
            cover += wgt;
        }
    }
    else
    {
        // an 8-bit texel through the light's two shade levels (Sample(const Indexed&))
        const float fu = clamp(u - 0.5, float(m.u0), float(m.u1)), fv = clamp(v - 0.5, float(m.v0), float(m.v1));
        const int x0 = int(floor(fu)), y0 = int(floor(fv));
        const float ax = fu - x0, ay = fv - y0;
        [unroll] for (int k = 0; k < 4; k++)
        {
            int x = min(x0 + (k & 1), m.u1), y = min(y0 + (k >> 1), m.v1);
            if (m.flags & 4) { x &= 255; y &= 255; }
            else if (x < 0 || y < 0 || x >= m.width) continue;
            const float wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
            if (wgt <= 0) continue;
            const uint at = uint(y) * uint(m.width) + uint(x);
            if (at >= uint(m.height)) continue;
            const uint texel = ByteAt(m.base + at);
            if ((m.flags & 8) && texel == 0) continue;
            const float3 a = Channels(Levels[m.levels + uint(la) * 256 + texel]);
            const float3 b = Channels(Levels[m.levels + uint(lb) * 256 + texel]);
            acc += wgt * (a * (1 - lf) + b * lf);
            cover += wgt;
        }
    }
}

PsOut PsMain(VsOut i)
{
    PsOut o;
    o.colour = float4(0, 0, 0, 1);
    // (the owner: anisotropic filtering) the pixel's footprint in texels, taken before anything leaves early (the
    // quad's pixels are one triangle's, so its material's the same in all four)
    const float2 dx = ddx(i.tex.xy), dy = ddy(i.tex.xy);
    if (i.mat == SKY)
    {
        // the sky: from the top to the horizon's row, then the horizon's colour (Target::Sky)
        const float y = floor(i.clip.y);
        const float t = horizon <= 0 ? 1.0 : clamp(y / horizon, 0.0, 1.0);
        o.colour.rgb = floor(Channels(skyTop) * (1 - t) + Channels(skyHorizon) * t + 0.5) / 255.0;
        o.depth = 0;
        o.ground = 0;
        return o;
    }
    const Material m = Mats[i.mat];
    const float z = i.tex.w;
    o.depth = 1.0 / max(1.0, z - i.bias);
#ifdef OBJECTS
    // the ground nearer: hidden by it; else its order value (Raster3D.h OrderValue: OrderSpan 192, OrderBands 6144)
    if (o.depth <= Ground.Load(int3(int2(i.clip.xy), 0))) discard;
    o.depth = (i.ord.x + clamp(0.5 + (i.ord.y - (z - i.bias)) / 384.0, 0.0, 0.9999)) / 6144.0;
    o.ground = 1.0 / max(1.0, z);
#else
    o.ground = o.depth;
#endif
    const float u = i.tex.x, v = i.tex.y;
    if (m.mode == 0)
    {
        o.colour.rgb = Channels(m.tint) / 255.0;
        return o;
    }
    float3 acc = 0;
    float cover = 0;
    int la = 0, lb = 0;
    float lf = 0;
    if (m.mode != 1)
    {
        const float lv = clamp(i.tex.z / 4.0, 0.0, float(m.levelCount - 1));
        la = int(lv); lb = min(la + 1, m.levelCount - 1);
        lf = lv - la;
    }
    // (the owner: anisotropic filtering) where the pixel covers more than a texel along its longer axis (the ground
    // slanting away), samples spread along that axis, as many as it covers up to the setting's; one sample (1, the
    // setting off) is the software's own picture
    const float2 major = dot(dx, dx) >= dot(dy, dy) ? dx : dy;
    const uint taps = (aniso > 1 && (m.flags & 64) == 0) ? clamp(uint(ceil(length(major))), 1u, min(aniso, 16u)) : 1u;
    if (taps <= 1) Taps(m, u, v, la, lb, lf, acc, cover);
    else
    {
        for (uint t = 0; t < taps; t++)
        {
            const float2 at = float2(u, v) + major * ((float(t) + 0.5) / float(taps) - 0.5);
            Taps(m, at.x, at.y, la, lb, lf, acc, cover);
        }
        acc /= float(taps);
        cover /= float(taps);
    }
    if (cover < 0.5) discard;
    // (64) a shadow: its picture's colour (Sample's, rounded), which what's there is multiplied by (the pipeline's blend)
    if (m.flags & 64) { o.colour = float4(floor(acc / cover + 0.5) / 255.0, 1.0); return o; }
    float3 gain = 1.0, add = 0.0;
    if (m.flags & 16)
    {
        // the shade map between its four nearest (core/Raster3D.cpp ShadeAt)
        const float sx = clamp((u - 0.5) * m.shadeScale, 0.0, float(m.shadeW - 1)), sy = clamp((v - 0.5) * m.shadeScale, 0.0, float(m.shadeH - 1));
        const int x0 = min(int(sx), max(0, m.shadeW - 2)), y0 = min(int(sy), max(0, m.shadeH - 2));
        const int x1 = min(x0 + 1, m.shadeW - 1), y1 = min(y0 + 1, m.shadeH - 1);
        const float ax = sx - x0, ay = sy - y0;
        const uint i00 = uint(y0 * m.shadeW + x0) * 2, i10 = uint(y0 * m.shadeW + x1) * 2;
        const uint i01 = uint(y1 * m.shadeW + x0) * 2, i11 = uint(y1 * m.shadeW + x1) * 2;
        [unroll] for (uint k = 0; k < 2; k++)
        {
            const float3 b = (ShadeWord(i00 + k) * (1 - ax) + ShadeWord(i10 + k) * ax) * (1 - ay) + (ShadeWord(i01 + k) * (1 - ax) + ShadeWord(i11 + k) * ax) * ay;
            if (k == 0) gain = b / 32.0; else add = (b - 128.0) * 2.0;
        }
    }
    o.colour.rgb = Finish(clamp(acc / cover * gain + add, 0.0, 255.0), m.tint);
    // (a see-through picture: its pipeline blends half over what's there; the alpha's 0.5 for that)
    o.colour.a = (m.flags & 2) ? 0.5 : 1.0;
    return o;
}
#endif
#endif
