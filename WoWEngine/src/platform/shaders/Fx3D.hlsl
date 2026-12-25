// MODERN ([Modern] "3D effects"): the 3D view's pixel shader effects, drawn over the scene Walk3D.hlsl made, at the
// picture's own size. Compiled with it by tools/build_shaders.py. Two draws into one picture:
//
// SCENE: the scene's picture copied, shifted where the air's hot (heat shimmer, blast rings) and lit by the effects'
// coloured lights (each pixel's place in the world found from the distance the scene's passes kept).
// QUAD: each effect a rectangle on the screen round its line (or point), its shape worked out per pixel: heat rays,
// gunfire, shells' trails, lightning, rings, sprays, glows, bursts, fireballs, smoke. Blended premultiplied (alpha 0 adds light; more covers). Hidden
// where the scene's nearer.

#define MAX_LIGHTS 48
#define MAX_HAZE 32
#define MAX_ITEMS 63        // (a draw's: 4 KB of uniforms is all that's bound)

// (all kept as float4s: the same layout in SPIR-V and DXIL)
struct Frame
{
    float4 eye;         // the camera (x, y, z), the time in seconds
    float4 right;       // its axes; w: the focal length in the picture's pixels
    float4 up;          // w: the picture's width
    float4 ahead;       // w: the picture's height
};

float Hash(float2 p)
{
    // (in whole numbers: exact however far along the noise has run)
    const uint2 q = uint2(int2(floor(p * 16.0)));
    uint h = q.x * 1597334677u ^ q.y * 3812015801u;
    h = (h ^ (h >> 15)) * 2246822519u;
    return float((h ^ (h >> 13)) & 0xFFFFu) / 65535.0;
}

float Noise(float2 p)
{
    const float2 i = floor(p), f = frac(p);
    const float2 k = f * f * f * (f * (f * 6 - 15) + 10);
    return lerp(lerp(Hash(i), Hash(i + float2(1, 0)), k.x), lerp(Hash(i + float2(0, 1)), Hash(i + float2(1, 1)), k.x), k.y);
}

float Fbm(float2 p)
{
    // (each octave turned, so the noise's square grid doesn't show)
    const float2 q = float2(p.x * 0.8 - p.y * 0.6, p.x * 0.6 + p.y * 0.8);
    const float2 s = float2(p.x * 0.28 - p.y * 0.96, p.x * 0.96 + p.y * 0.28);
    return Noise(q) * 0.55 + Noise(s * 2.13 + 7.1) * 0.3 + Noise(p * 4.37 + 3.7) * 0.15;
}

struct VsOut
{
    float4 clip : SV_Position;
    nointerpolation uint item : TEXCOORD0;
};

#ifdef SCENE

#ifdef VERTEX
VsOut VsMain(uint id : SV_VertexID)
{
    VsOut o;
    const float2 p = float2(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0);
    o.clip = float4(p, 0, 1);
    o.item = 0;
    return o;
}
#else
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float4> Scene : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState SceneSampler : register(s0, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] Texture2D<float> GroundDist : register(t1, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] SamplerState GroundSampler : register(s1, space2);
[[vk::combinedImageSampler]] [[vk::binding(2, 2)]] Texture2D<float> ObjectDist : register(t2, space2);
[[vk::combinedImageSampler]] [[vk::binding(2, 2)]] SamplerState ObjectSampler : register(s2, space2);

[[vk::binding(0, 3)]] cbuffer SceneFx : register(b0, space3)
{
    Frame frame;
    float4 counts;                      // lights, haze
    float4 lights[MAX_LIGHTS * 3];      // a (x, y, z), its reach; b (x, y, z), its strength; its colour
    float4 haze[MAX_HAZE * 3];          // screen a (x, y), view distance, radius in pixels; b the same; strength, blast's age (-1 shimmer), seed
};

float4 PsMain(VsOut i) : SV_Target0
{
    const float2 size = float2(frame.up.w, frame.ahead.w);
    const float2 px = i.clip.xy;
    const float2 uv = px / size;
    const float time = frame.eye.w;
    float d = ObjectDist.SampleLevel(ObjectSampler, uv, 0);
    if (d <= 0) d = GroundDist.SampleLevel(GroundSampler, uv, 0);
    const float z = d > 0 ? 1.0 / d : 1e9;

    // the hot air: the picture looked up a little aside
    float2 shift = 0;
    float warm = 0;
    for (int k = 0; k < int(counts.y); k++)
    {
        const float4 a = haze[k * 3], b = haze[k * 3 + 1], p = haze[k * 3 + 2];
        const float2 ab = b.xy - a.xy;
        const float len2 = dot(ab, ab);
        const float t = len2 > 0.001 ? saturate(dot(px - a.xy, ab) / len2) : 0;
        const float2 off = px - (a.xy + ab * t);
        const float r = lerp(a.w, b.w, t);
        const float dist = length(off);
        if (p.y >= 0)
        {
            // a blast's ring, running outward
            const float ring = a.w * (0.2 + p.y * 1.4);
            const float wide = max(3.0, a.w * 0.22);
            const float e = (dist - ring) / wide;
            if (abs(e) < 1 && z > a.z - 40) shift -= off / max(dist, 1.0) * sin(e * 3.14159) * p.x * (1 - p.y) * wide * 0.6;
            continue;
        }
        if (dist >= r || z < lerp(a.z, b.z, t) - 30) continue;
        const float fall = 1 - dist / r;
        const float2 q = float2(px.x * 0.09 + p.z, px.y * 0.09 + time * 5.0);      // (the shimmer rising)
        shift += (float2(Noise(q), Noise(q + 31.7)) - 0.5) * fall * fall * p.x * 2;
        warm = max(warm, fall * fall * p.x);
    }
    shift = clamp(shift, -18.0, 18.0);
    float3 colour = Scene.SampleLevel(SceneSampler, (px + shift) / size, 0).rgb;

    // the effects' light on what's there
    if (d > 0 && counts.x > 0)
    {
        const float focal = frame.right.w;
        const float x = (px.x - size.x * 0.5) / focal, y = (size.y * 0.5 - px.y) / focal;
        const float3 world = frame.eye.xyz + (frame.ahead.xyz + frame.right.xyz * x + frame.up.xyz * y) * z;
        float3 sum = 0;
        for (int k = 0; k < int(counts.x); k++)
        {
            const float4 a = lights[k * 3], b = lights[k * 3 + 1], c = lights[k * 3 + 2];
            const float3 ab = b.xyz - a.xyz;
            const float len2 = dot(ab, ab);
            const float t = len2 > 0.001 ? saturate(dot(world - a.xyz, ab) / len2) : 0;
            const float dist = length(world - (a.xyz + ab * t));
            if (dist >= a.w) continue;
            const float att = 1 - dist / a.w;
            sum += c.rgb * att * sqrt(att) * b.w;
        }
        // what's there brightened in the light's colour, and a little of the light itself so black ground shows it
        sum = sum / (1 + sum * 0.25);     // (lights piled up never wash the picture out)
        colour = colour * (1 + sum * 1.5) + sum * 0.24;
        colour = colour / max(1.0, max(colour.r, max(colour.g, colour.b)) * 0.8 + 0.2);
    }
    colour += warm * float3(0.025, 0.008, 0.0);
    return float4(colour, 1);
}
#endif

#else   // QUAD

#ifdef VERTEX
[[vk::binding(0, 1)]] cbuffer QuadFx : register(b0, space1)
{
    Frame frame;
    float4 items[MAX_ITEMS * 4];        // screen a (x, y), view distance, radius in pixels; b the same; colour, strength; kind, age, seed, length in the world
};

VsOut VsMain(uint id : SV_VertexID, uint item : SV_InstanceID)
{
    VsOut o;
    const float4 a = items[item * 4], b = items[item * 4 + 1], p = items[item * 4 + 3];
    const int kind = int(p.x + 0.5);
    const bool isBeam = kind <= 1 || (kind >= 5 && kind <= 8) || kind == 11;
    float r = max(a.w, b.w) * (kind == 6 ? 5.0 : isBeam ? 3.2 : 2.0) + 2;
    float2 along = b.xy - a.xy;
    const float len = length(along);
    along = len > 0.001 ? along / len : float2(1, 0);
    const float2 across = float2(-along.y, along.x);
    static const float2 corners[6] = { float2(0, -1), float2(1, -1), float2(1, 1), float2(0, -1), float2(1, 1), float2(0, 1) };
    const float2 c = corners[id % 6];
    const float2 px = (c.x > 0.5 ? b.xy + along * r : a.xy - along * r) + across * c.y * r;
    o.clip = float4(px.x / frame.up.w * 2 - 1, 1 - px.y / frame.ahead.w * 2, 0, 1);
    o.item = item;
    return o;
}
#else
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float> GroundDist : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState GroundSampler : register(s0, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] Texture2D<float> ObjectDist : register(t1, space2);
[[vk::combinedImageSampler]] [[vk::binding(1, 2)]] SamplerState ObjectSampler : register(s1, space2);

[[vk::binding(0, 3)]] cbuffer QuadFx : register(b0, space3)
{
    Frame frame;
    float4 items[MAX_ITEMS * 4];
};

float4 PsMain(VsOut i) : SV_Target0
{
    const float2 size = float2(frame.up.w, frame.ahead.w);
    const float2 px = i.clip.xy;
    const float time = frame.eye.w;
    const float4 a = items[i.item * 4], b = items[i.item * 4 + 1], c = items[i.item * 4 + 2], p = items[i.item * 4 + 3];
    const int kind = int(p.x + 0.5);
    const float age = p.y, seed = p.z, world = p.w;

    const float2 ab = b.xy - a.xy;
    const float len2 = dot(ab, ab);
    const float raw = len2 > 0.001 ? dot(px - a.xy, ab) / len2 : 0;     // (along the line, past its ends too)
    const float t = saturate(raw);
    const float2 off = px - (a.xy + ab * t);
    const float r = max(0.5, lerp(a.w, b.w, t));
    const float s = length(off) / r;

    // hidden where the scene's nearer (softly: a glow sinks into the ground, not cut by it)
    float d = ObjectDist.SampleLevel(ObjectSampler, px / size, 0);
    if (d <= 0) d = GroundDist.SampleLevel(GroundSampler, px / size, 0);
    float seen = 1;
    if (d > 0)
    {
        const float z = 1.0 / lerp(1.0 / a.z, 1.0 / b.z, t);
        const float soft = (kind <= 1 || (kind >= 5 && kind <= 8)) ? 14.0 : 40.0;
        // (a heat ray skimming the ground stays whole: hidden only well behind what's in the way)
        seen = kind == 0 ? saturate((1.0 / d - z + 45.0) / 15.0) : saturate((1.0 / d - z + soft) / soft);
    }
    if (seen <= 0) discard;

    float3 light = 0;
    float cover = 0;
    if (kind == 0)
    {
        // a heat ray: a white-hot heart in a flickering sheath, as strong from end to end
        const float along = t * world;
        const float flicker = 0.9 + 0.2 * Noise(float2(along / 18.0 - time * 26.0, seed));
        const float side = dot(off, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r;
        const float core = exp(-s * s * 14.0);
        const float inner = exp(-s * s * 2.6);
        const float halo = exp(-s * 1.5) * 0.42;
        light = c.rgb * (inner * 1.1 + halo) * flicker + lerp(c.rgb, float3(1, 1, 1), 0.85) * core * 1.3;
        if (age > 0.5 && age < 1.5) light *= 0.8 + 0.35 * pow(0.5 + 0.5 * sin(along / 11.0 - time * 60.0), 2.0);    // (a rapid ray's pulses)
        // (its heart covers what's behind: light only added looked see-through over bright ground)
        cover = saturate(inner * 1.2);
        if (age > 1.5)
        {
            // frost: glints of ice about the beam
            const float2 cell = floor(float2(along / 7.0 - time * 14.0, side * 2.0));
            const float glint = step(0.9, Hash(cell + seed)) * exp(-s * 1.2) * (raw >= 0 && raw <= 1 ? 1.0 : 0.0);
            light += float3(0.85, 0.97, 1.0) * glint * 0.9;
        }
    }
    else if (kind == 1 && age > 0.5)
    {
        // (a pom-pom's round) only a thin line, fading to its tail: no glow about it, no bright head
        light = c.rgb * exp(-s * s * 3.0) * (1 - t * 0.75) * (raw >= 0 && raw <= 1 ? 1.0 : 0.0);
    }
    else if (kind == 1)
    {
        // a shell or bullet and its trail: a at the head, fading to b
        const float fade = pow(1 - t, 1.6);
        const float core = exp(-s * s * 7.0);
        const float halo = exp(-s * 2.0) * 0.35;
        light = (lerp(c.rgb, float3(1, 1, 0.92), core * fade) * core * 1.5 + c.rgb * halo) * fade;
        // (the head bright)
        const float h = length(px - a.xy) / max(0.5, a.w);
        light += lerp(c.rgb, float3(1, 1, 1), 0.6) * exp(-h * h * 1.8) * 0.9;
    }
    else if (kind == 2)
    {
        // a glow
        light = c.rgb * (exp(-s * s * 3.2) * 0.8 + exp(-s * 2.2) * 0.3) + float3(1, 0.9, 0.6) * exp(-s * s * 22.0) * 0.3;
    }
    else if (kind == 3)
    {
        // a burst: rays thrown out, gone by the end of its age
        const float ang = atan2(off.y, off.x);
        const float spokes = pow(Noise(float2(ang * 7.0 + seed * 3.1, seed)), 4.0) * 3.2 + pow(Noise(float2(ang * 17.0, seed + 5.0)), 6.0) * 2.4;
        const float reach = 0.35 + age * 1.5;
        const float ray = spokes * saturate(1 - s / reach) * saturate(s * 4.0);
        const float fade = (1 - age) * (1 - age);
        light = lerp(c.rgb, float3(1, 0.85, 0.5), saturate(1 - s * 2.0)) * (ray + exp(-s * s * 9.0) * 0.5) * fade;
    }
    else if (kind == 4)
    {
        // a fireball (replacing the sprite): boiling outward, white to orange, then dark smoke
        const float2 q = off / r;
        const float grow = 0.45 + 0.85 * sqrt(age);
        const float n = Fbm(q * 3.0 + float2(seed, -time * 1.6 - age * 2.0));
        const float n2 = Fbm(q * 6.0 - float2(time * 2.4, seed));
        const float e = length(q) / grow + (n - 0.5) * 0.9;
        const float body = smoothstep(0.0, 0.5, 1.0 - e);
        const float heat = saturate(1.65 - age * 1.5 - e * 0.5 + (n2 - 0.5) * 1.2);
        const float3 fire = lerp(lerp(float3(0.35, 0.05, 0.0), c.rgb * float3(1.2, 0.85, 0.5), saturate(heat * 1.7)),
                                 lerp(c.rgb * float3(1.15, 0.9, 0.55), float3(1.1, 0.85, 0.4), saturate((heat - 0.6) * 2.5)), smoothstep(0.45, 0.75, heat));
        const float smoke = saturate(1 - heat * 2.2);
        const float fade = saturate((1 - age) * 2.2);
        cover = body * lerp(0.95, 0.65, smoke) * fade;
        light = lerp(fire, float3(0.09, 0.08, 0.075) * (0.6 + n2), smoke) * cover;
        light += c.rgb * exp(-s * s * 2.0) * 0.35 * saturate(1 - age * 1.6);
    }
    else if (kind == 6)
    {
        // lightning: two jagged arcs and their branches, struck anew many times a second, pinned at both ends
        const float along = raw * world;
        const float inside = raw >= 0 && raw <= 1 ? 1.0 : 0.0;
        const float pin = saturate(min(raw, 1 - raw) * 6.0);
        const float side = dot(off, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r;
        const float strike = floor(time * 22.0);
        float glow = 0, core = 0;
        for (int k = 0; k < 3; k++)
        {
            const float o = seed + strike * 7.31 + k * 19.7;
            const float wig = ((Noise(float2(along / 30.0, o)) - 0.5) * 5.0 + (Noise(float2(along / 8.0, o + 3.0)) - 0.5) * 2.2 + (Noise(float2(along / 3.0, o + 9.0)) - 0.5) * 0.8) * pin * (k == 2 ? 1.6 : 1.0);
            const float e = abs(side - wig);
            const float thin = k == 2 ? step(0.55, Noise(float2(along / 40.0, o + 11.0))) * 0.55 : 1.0;
            glow += exp(-e * 2.6) * 0.3 * thin;
            core += exp(-e * e * 30.0) * thin;
        }
        light = (c.rgb * glow + lerp(c.rgb, float3(1, 1, 1), 0.8) * core) * inside * (0.75 + 0.5 * Hash(float2(strike, seed)));
    }
    else if (kind == 7)
    {
        // rings running down the line (the mind weapons, the X-ray, the neutraliser): age is how strong the line itself is
        const float along = raw * world;
        const float inside = raw >= 0 && raw <= 1 ? 1.0 : 0.0;
        const float side = dot(off, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r;
        const float phase = frac((along - time * 190.0) / 34.0 + seed * 0.21);
        const float width = 0.55 + 0.75 * saturate(raw);
        // each ring an arc, bowed forward
        const float bow = (phase - 0.5) * 34.0 / max(r, 1.0) + (side * side) / (width * width) * 0.6;
        const float ring = exp(-bow * bow * 3.0) * saturate((width - abs(side)) * 4.0 + 0.4);
        const float axis = exp(-side * side * 9.0) * age;
        light = c.rgb * (ring * 0.95 + exp(-s * 2.0) * 0.14 + axis * 0.8) + float3(1, 1, 1) * exp(-side * side * 40.0) * age * 0.7;
        light *= inside;
    }
    else if (kind == 8)
    {
        // a sticky spray: globs thrown along the line, widening, opaque
        const float along = raw * world;
        const float inside = raw >= 0 && raw <= 1 ? 1.0 : 0.0;
        const float side = dot(off, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r;
        const float spread = 0.25 + saturate(raw) * 1.1;
        const float n = Fbm(float2((along - time * 260.0) / 9.0, side * 2.2 + seed));
        const float body = saturate((n - 0.42) * 5.0) * saturate((spread - abs(side)) * 2.5) * inside;
        const float shine = saturate((n - 0.68) * 6.0);
        cover = body * 0.85;
        light = (c.rgb * (0.55 + n * 0.5) + float3(0.5, 0.5, 0.4) * shine) * cover;
    }
    else if (kind == 9)
    {
        // a puff of smoke or dust, growing and thinning with its age
        const float2 q = off / r;
        const float grow = 0.55 + age * 0.9;
        const float n = Fbm(q * 2.6 + float2(seed, seed * 0.37 - time * 0.5));
        const float e = length(q) / grow + (n - 0.5) * 1.1;
        cover = saturate((1.0 - e) * 2.0) * (1 - age) * 0.8;
        light = c.rgb * (0.7 + 0.6 * n) * cover;
    }
    else if (kind == 10)
    {
        // a shock ring running outward
        const float ang = atan2(off.y, off.x);
        const float rr = 0.15 + sqrt(age) * 1.7;
        const float e = (s - rr) * 9.0;
        light = c.rgb * exp(-e * e) * (1 - age) * (1 - age) * (0.7 + 0.6 * Noise(float2(ang * 9.0, seed)));
    }
    else if (kind == 11)
    {
        // a muzzle's blast: a gout of flame from a, swelling then drawn out to tongues at b, its edge boiling
        const float along = raw * sqrt(len2) / r;         // (in widths from the mouth)
        const float full = max(sqrt(len2) / r, 0.001);
        const float x = raw;
        const float side = dot(px - a.xy, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r;
        const float n = Fbm(float2(along * 1.0 - time * 30.0, side * 1.3 + seed));
        const float n2 = Fbm(float2(along * 3.4 - time * 55.0, side * 3.5 - seed));
        const float reachTo = 1.0 + (n2 - 0.5) * 0.7;                  // (ragged at the tip)
        const float u = saturate(x / reachTo);
        const float wide = 0.25 + 2.6 * pow(u, 0.6) * (1.0 - u * u);   // (narrow at the mouth, a bulb, a point)
        const float e = abs(side) / max(wide, 0.05) + (n - 0.5) * 0.8;
        const float body = smoothstep(1.15, 0.45, e) * smoothstep(-0.25 / full, 0.3 / full, x) * smoothstep(1.05, 0.7, u);
        const float heat = saturate(1.25 - u * 1.1 - e * 0.45 + (n2 - 0.5) * 0.8);
        const float3 fire = lerp(lerp(float3(0.55, 0.12, 0.02), c.rgb * float3(1.15, 0.95, 0.6), saturate(heat * 2.0)),
                                 float3(1.15, 1.02, 0.7), smoothstep(0.55, 0.95, heat));
        cover = body * 0.92;
        light = fire * cover + c.rgb * exp(-e * e * 0.8) * 0.18 * saturate(1.0 - x) * step(0.0, x);
    }
    else
    {
        // gunfire: bullets down the line, each a bright dash with its trail, and a faint streak of smoke
        const float along = raw * world;
        const float spacing = 62.0, speed = 1100.0;
        const float cell = (along - time * speed) / spacing + seed * 0.137;
        const float f = frac(cell);        // (0 the trail's end, 1 the bullet)
        const float there = Hash(float2(floor(cell), seed)) < 0.72 ? 1.0 : 0.0;
        const float dash = pow(saturate((f - 0.35) / 0.65), 2.2) * there * (raw >= 0 && raw <= 1 ? 1.0 : 0.0);
        const float jitter = (Hash(float2(floor(cell), seed + 3.0)) - 0.5) * 1.6;
        const float side = dot(off, float2(-ab.y, ab.x) / max(sqrt(len2), 0.001)) / r - jitter;
        const float core = exp(-side * side * 6.0);
        const float halo = exp(-abs(side) * 1.8) * 0.35;
        light = (lerp(c.rgb, float3(1, 1, 0.9), dash) * core * 1.6 + c.rgb * halo) * dash;
        light += float3(0.6, 0.55, 0.5) * exp(-s * s * 3.0) * 0.07 * (raw >= 0 && raw <= 1 ? 1.0 : 0.0);
    }
    // (what's bright keeps its own colour over bright ground: light only added washed out to white by day)
    if (kind <= 3 || kind == 6 || kind == 7 || kind == 5) cover = max(cover, saturate(max(light.r, max(light.g, light.b)) * 0.6));
    // (gone before the rectangle's edges: many faint ones stacked showed their squares)
    const float reach = kind == 6 ? 5.0 : (kind <= 1 || (kind >= 5 && kind <= 8) || kind == 11) ? 3.2 : 2.0;
    const float edge = saturate((reach - s) / (reach * 0.4));
    return float4(light * c.a * seen * edge, cover * c.a * seen * edge);
}
#endif
#endif
