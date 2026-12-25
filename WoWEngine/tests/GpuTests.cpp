// MODERN (V034-PLAN.md 4.3, the GPU's drawing, step 1): one scene of every kind Walk about draws (the sky, the
// ground's picture on its heights, standing pictures with see-through texels and a tint, 8-bit model faces through
// a shade table's levels with colour 0 see-through, and a see-through effect drawn half over the rest), drawn by the
// software (core/Raster3D) and through SDL_GPU (platform/Gpu3D), the two pictures compared. No game files.
//
//   wowgputest [folder]   the pictures written there too (software.bmp, gpu.bmp, diff.bmp)
//
// Passes, saying so, where there's no GPU device (a machine with no graphics). WOWENGINE_GPU_DRIVER picks the driver.
#include "core/Raster3D.h"
#include "platform/Gpu3D.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace wow;

namespace
{
    struct Scene
    {
        std::vector<uint32_t> ground;
        int gw = 128, gh = 128;
        std::vector<float> height;
        std::vector<uint32_t> sprite, smoke;
        int spW = 24, spH = 40;
        std::vector<uint8_t> atlas;
        std::vector<uint32_t> shadowPic;     // (a soft shadow: grey, darkest in the middle)
        std::vector<std::vector<uint32_t>> levelTables;
        std::vector<const uint32_t*> levels;

        Scene()
        {
            ground.resize(size_t(gw) * size_t(gh));
            height.resize(ground.size());
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++)
                {
                    const bool check = ((x / 8) + (y / 8)) & 1;
                    const uint32_t r = uint32_t(40 + x), g = uint32_t(check ? 150 : 90), b = uint32_t(40 + y);
                    ground[size_t(y) * size_t(gw) + size_t(x)] = 0xFF000000u | r << 16 | g << 8 | b;
                    height[size_t(y) * size_t(gw) + size_t(x)] = float(30 * std::sin(x * 0.07) * std::cos(y * 0.05));
                }
            // a standing figure: a lit body, see-through round it (an L shape, so a flip shows)
            sprite.assign(size_t(spW) * size_t(spH), 0);
            for (int y = 0; y < spH; y++)
                for (int x = 0; x < spW; x++)
                    if ((x >= 4 && x < 12 && y >= 2 && y < 38) || (x >= 4 && x < 22 && y >= 30 && y < 38))
                        sprite[size_t(y) * size_t(spW) + size_t(x)] = 0xFF000000u | uint32_t(200 - y * 3) << 16 | uint32_t(60 + x * 5) << 8 | 30u;
            smoke.assign(size_t(spW) * size_t(spH), 0);
            for (int y = 0; y < spH; y++)
                for (int x = 0; x < spW; x++)
                    if (std::hypot(x - spW / 2.0, y - spH / 2.0) < 11) smoke[size_t(y) * size_t(spW) + size_t(x)] = 0xFFE0E0F0u;
            shadowPic.resize(16 * 16);
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++)
                {
                    const double d = std::hypot(x - 7.5, y - 7.5) / 8.0;
                    shadowPic[size_t(y) * 16 + size_t(x)] = 0xFF000000u | uint32_t(std::clamp(int(140 + 115 * d), 140, 255)) * 0x010101u;
                }
            // a 256 x 64 atlas: stripes, colour 0 see-through in a hole
            atlas.assign(256 * 64, 0);
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 256; x++)
                {
                    const bool hole = std::hypot(double((x & 63) - 32), double(y - 32)) < 9;
                    atlas[size_t(y) * 256 + size_t(x)] = hole ? 0 : uint8_t(((x / 6 + y / 6) & 1) ? 30 : 230);
                }
            // 13 levels, darker to brighter, each colour its own hue
            for (int l = 0; l < 13; l++)
            {
                std::vector<uint32_t> t(256);
                for (int n = 0; n < 256; n++)
                {
                    const double k = (l + 3) / 15.0;
                    t[size_t(n)] = uint32_t(std::min(255.0, n * k)) << 16 | uint32_t(std::min(255.0, (255 - n) * k)) << 8 | uint32_t(std::min(255.0, 128 * k));
                }
                levelTables.push_back(std::move(t));
            }
            for (const auto& t : levelTables) levels.push_back(t.data());
        }

        void Draw(r3d::Painter& p, const r3d::Camera& cam) const
        {
            p.Sky(cam, 0xFF203050u, 0xFF9AB0C8u);
            constexpr double Step = 8;
            const r3d::Texture tex{ ground.data(), gw, gh, true };
            for (int j = 0; j + 4 < gh; j += 4)
                for (int i = 0; i + 4 < gw; i += 4)
                {
                    auto vert = [&](int ii, int jj) {
                        r3d::Vertex v;
                        v.x = ii * Step; v.y = jj * Step; v.z = height[size_t(jj) * size_t(gw) + size_t(ii)];
                        v.u = ii + 0.5; v.v = jj + 0.5;
                        return v;
                    };
                    const r3d::Vertex a = vert(i, j), b = vert(i + 4, j), c = vert(i + 4, j + 4), d = vert(i, j + 4);
                    const r3d::Vertex t1[3] = { a, b, c }, t2[3] = { a, c, d };
                    p.Triangle(cam, t1, &tex);
                    p.Triangle(cam, t2, &tex);
                }
            double r[3], u[3], f[3];
            cam.Axes(r, u, f);
            auto standing = [&](const std::vector<uint32_t>& px, double x, double y, double z, bool half, uint32_t tint) {
                const r3d::Texture t{ px.data(), spW, spH, false, half, tint };
                const int ax = spW / 2, ay = spH;
                auto corner = [&](double cx, double cy) {
                    const double dx = (cx - ax) * 2, dy = (ay - cy) * 2;
                    r3d::Vertex v;
                    v.x = x + r[0] * dx + u[0] * dy; v.y = y + r[1] * dx + u[1] * dy; v.z = z + r[2] * dx + u[2] * dy;
                    v.u = cx; v.v = cy;
                    return v;
                };
                const r3d::Vertex a = corner(0, 0), b = corner(spW, 0), c = corner(spW, spH), d = corner(0, spH);
                const r3d::Vertex t1[3] = { a, b, c }, t2[3] = { a, c, d };
                p.Triangle(cam, t1, &t, 0, 24);
                p.Triangle(cam, t2, &t, 0, 24);
            };
            standing(sprite, 420, 500, 10, false, 0);
            standing(sprite, 560, 420, 0, false, 0xFFFF2020u);
            // a model: a box of 8-bit faces, lit unevenly, each face its own texels' box
            const double bx = 480, by = 380, bz = 0, s = 40;
            const double P[8][3] = { { bx - s, by - s, bz }, { bx + s, by - s, bz }, { bx + s, by + s, bz }, { bx - s, by + s, bz },
                                     { bx - s, by - s, bz + 2 * s }, { bx + s, by - s, bz + 2 * s }, { bx + s, by + s, bz + 2 * s }, { bx - s, by + s, bz + 2 * s } };
            const int Q[5][4] = { { 0, 1, 5, 4 }, { 1, 2, 6, 5 }, { 2, 3, 7, 6 }, { 3, 0, 4, 7 }, { 4, 5, 6, 7 } };
            for (int q = 0; q < 5; q++)
            {
                r3d::Indexed t{ atlas.data(), atlas.size(), levels.data(), int(levels.size()), true, q * 50, 0, q * 50 + 63, 63 };
                const double uv[4][2] = { { q * 50.0, 63 }, { q * 50.0 + 63, 63 }, { q * 50.0 + 63, 0 }, { q * 50.0, 0 } };
                r3d::Vertex v[4];
                for (int k = 0; k < 4; k++)
                {
                    v[k].x = P[Q[q][k]][0]; v[k].y = P[Q[q][k]][1]; v[k].z = P[Q[q][k]][2];
                    v[k].u = uv[k][0]; v[k].v = uv[k][1];
                    v[k].light = 8 + q * 9 + k * 3;
                }
                const r3d::Vertex t1[3] = { v[0], v[1], v[2] }, t2[3] = { v[0], v[2], v[3] };
                p.Triangle(cam, t1, t, 2);
                p.Triangle(cam, t2, t, 2);
                if (q == 2) { t.tint = 0xFF30E040u; p.Triangle(cam, t1, t, 3); }       // (a tinted face over it, as "what's missing")
            }
            // (the shadows) two overlapping shadow quads on the ground beside the box, masked by the atlas's holes:
            // what's under them darkened once, the overlap no darker
            for (int sq = 0; sq < 2; sq++)
            {
                const r3d::Texture t{ shadowPic.data(), 16, 16, true };
                const double cx = 560 + sq * 30, cy = 330 + sq * 20, hs = 40;
                const double uv[4][2] = { { 0, 16 }, { 16, 16 }, { 16, 0 }, { 0, 0 } };
                const double off[4][2] = { { -hs, -hs }, { hs, -hs }, { hs, hs }, { -hs, hs } };
                r3d::Vertex v[4];
                for (int k = 0; k < 4; k++)
                {
                    v[k].x = cx + off[k][0]; v[k].y = cy + off[k][1];
                    const int gi = std::clamp(int(v[k].x / Step), 0, gw - 1), gj = std::clamp(int(v[k].y / Step), 0, gh - 1);
                    v[k].z = height[size_t(gj) * size_t(gw) + size_t(gi)];
                    v[k].u = uv[k][0]; v[k].v = uv[k][1];
                }
                const r3d::Vertex t1[3] = { v[0], v[1], v[2] }, t2[3] = { v[0], v[2], v[3] };
                p.Shadow(cam, t1, t, 6);
                p.Shadow(cam, t2, t, 6);
            }
            // the see-through effect, last
            standing(smoke, 500, 460, 30, true, 0);
        }
    };

    void WriteBmp(const std::string& path, const std::vector<uint32_t>& px, int w, int h)
    {
        std::ofstream f(path, std::ios::binary);
        const uint32_t size = 54 + uint32_t(w * h * 4);
        auto u32 = [&](uint32_t v) { f.put(char(v)); f.put(char(v >> 8)); f.put(char(v >> 16)); f.put(char(v >> 24)); };
        auto u16 = [&](uint16_t v) { f.put(char(v)); f.put(char(v >> 8)); };
        f.put('B'); f.put('M'); u32(size); u32(0); u32(54);
        u32(40); u32(uint32_t(w)); u32(uint32_t(-h)); u16(1); u16(32); u32(0); u32(uint32_t(w * h * 4)); u32(2835); u32(2835); u32(0); u32(0);
        f.write(reinterpret_cast<const char*>(px.data()), std::streamsize(px.size() * 4));
    }
}

int main(int argc, char** argv)
{
    const std::string folder = argc > 1 ? argv[1] : "";
    if (!SDL_Init(SDL_INIT_VIDEO)) { std::printf("SKIPPED: SDL_Init failed (%s)\n", SDL_GetError()); return 0; }
    gpu3d::Painter* gpu = gpu3d::Painter::Get();
    if (!gpu) { std::printf("SKIPPED: no SDL_GPU device here\n"); SDL_Quit(); return 0; }
    std::printf("driver: %s\n", gpu->Driver());

    const Scene scene;
    struct View { const char* name; double x, y, z, yaw, pitch; int w, h, super; };
    const View views[] = {
        { "from above, supersampled", 480, 760, 260, 270, 32, 320, 240, 2 },
        { "low and turned, one sample", 300, 560, 60, 300, 8, 400, 300, 1 },
        { "straight down", 500, 450, 500, 270, 90, 256, 256, 2 },
        { "close by the box, the near plane cutting the ground", 470, 470, 40, 250, 20, 320, 240, 2 },
    };
    int failed = 0;
    uint64_t gen = 1;
    for (const View& v : views)
    {
        r3d::Camera cam;
        cam.x = v.x; cam.y = v.y; cam.z = v.z; cam.yaw = v.yaw; cam.pitch = v.pitch; cam.fov = 70;
        std::vector<uint32_t> soft(size_t(v.w) * size_t(v.h)), hard(soft.size());
        const uint64_t t0 = SDL_GetTicksNS();
        r3d::Target target(v.w, v.h, v.super);
        scene.Draw(target, cam);
        target.Finish(soft.data());
        const uint64_t t1 = SDL_GetTicksNS();
        gpu->Begin(v.w, v.h, v.super, gen);
        scene.Draw(*gpu, cam);
        if (!gpu->Finish(hard.data())) { std::printf("FAILED: %s: the GPU's picture wasn't drawn\n", v.name); failed++; continue; }
        const uint64_t t2 = SDL_GetTicksNS();
        // again, the pictures already on the GPU (the time a camera move takes)
        gpu->Begin(v.w, v.h, v.super, gen);
        scene.Draw(*gpu, cam);
        gpu->Finish(hard.data());
        const uint64_t t3 = SDL_GetTicksNS();

        double sum = 0;
        size_t off = 0;
        std::vector<uint32_t> diff(soft.size());
        for (size_t i = 0; i < soft.size(); i++)
        {
            int worst = 0;
            for (int s = 0; s < 24; s += 8)
            {
                const int d = std::abs(int((soft[i] >> s) & 255) - int((hard[i] >> s) & 255));
                sum += d;
                worst = std::max(worst, d);
            }
            if (worst > 24) off++;
            const uint32_t g = uint32_t(std::min(255, worst * 4));
            diff[i] = 0xFF000000u | g << 16 | g << 8 | g;
        }
        const double mean = sum / (soft.size() * 3.0), offPct = 100.0 * double(off) / double(soft.size());
        // the edges' samples differ a little (the two rasterisers' rules for a pixel on an edge); the rest matches
        const bool ok = mean < 1.5 && offPct < 1.0;
        std::printf("%s: %s %dx%d x%d: mean difference %.3f, pixels off by more than 24: %.3f%%; software %.1f ms, GPU %.1f ms (%.1f ms again)\n",
                    ok ? "ok" : "FAILED", v.name, v.w, v.h, v.super, mean, offPct, (t1 - t0) / 1e6, (t2 - t1) / 1e6, (t3 - t2) / 1e6);
        if (!ok) failed++;
        if (!folder.empty())
        {
            const std::string base = folder + "/" + std::to_string(&v - views) + "-";
            WriteBmp(base + "software.bmp", soft, v.w, v.h);
            WriteBmp(base + "gpu.bmp", hard, v.w, v.h);
            WriteBmp(base + "diff.bmp", diff, v.w, v.h);
        }
    }
    // (the owner: anisotropic filtering) the low view, its ground slanting away, with 16 samples: drawn, changed
    // (the far ground's texels averaged along the slant) yet still the same picture near enough
    {
        const View& v = views[1];
        r3d::Camera cam;
        cam.x = v.x; cam.y = v.y; cam.z = v.z; cam.yaw = v.yaw; cam.pitch = v.pitch; cam.fov = 70;
        std::vector<uint32_t> plain(size_t(v.w) * size_t(v.h)), filtered(plain.size());
        gpu->Begin(v.w, v.h, v.super, gen);
        scene.Draw(*gpu, cam);
        const bool a = gpu->Finish(plain.data());
        gpu3d::anisotropy = 16;
        gpu->Begin(v.w, v.h, v.super, gen);
        scene.Draw(*gpu, cam);
        const bool b = gpu->Finish(filtered.data());
        gpu3d::anisotropy = 1;
        double sum = 0;
        size_t changed = 0;
        for (size_t i = 0; i < plain.size(); i++)
        {
            int worst = 0;
            for (int s = 0; s < 24; s += 8)
            {
                const int d = std::abs(int((plain[i] >> s) & 255) - int((filtered[i] >> s) & 255));
                sum += d;
                worst = std::max(worst, d);
            }
            changed += worst > 0;
        }
        const double mean = sum / (plain.size() * 3.0), changedPct = 100.0 * double(changed) / double(plain.size());
        const bool ok = a && b && changed > 0 && mean < 12.0;
        std::printf("%s: anisotropic filtering x16 (%s): %.2f%% of pixels changed, mean difference %.3f\n",
                    ok ? "ok" : "FAILED", v.name, changedPct, mean);
        if (!ok) failed++;
        if (!folder.empty())
        {
            WriteBmp(folder + "/aniso-off.bmp", plain, v.w, v.h);
            WriteBmp(folder + "/aniso-16.bmp", filtered, v.w, v.h);
        }
    }
    // ([Modern] "3D effects") every kind of shape, a light and a patch of hot air over the scene from above: the
    // effects' shaders made and drawn
    {
        r3d::Camera cam;
        cam.x = 480; cam.y = 800; cam.z = 330; cam.yaw = 270; cam.pitch = 38; cam.fov = 70;
        const int w = 960, h = 640;
        std::vector<uint32_t> plain(size_t(w) * size_t(h)), lit(plain.size());
        gpu->Begin(w, h, 2, gen);
        scene.Draw(*gpu, cam);
        const bool a = gpu->Finish(plain.data());
        gpu3d::FxScene fx;
        fx.time = 3.21;
        const float rgb[11][3] = { { 1, .3f, .08f }, { 1, .6f, .2f }, { .35f, .6f, 1 }, { 1, .6f, .25f }, { 1, .55f, .2f }, { 1, .6f, .2f },
                                   { .35f, .6f, 1 }, { 1, .25f, .85f }, { .55f, .62f, .16f }, { .2f, .2f, .2f }, { 1, .85f, .6f } };
        const float ages[11] = { 0, 0, 0, .2f, .3f, 0, 0, .12f, 0, .2f, .4f };
        for (int k = 0; k <= gpu3d::Fx::Shock; k++)
        {
            gpu3d::Fx f;
            f.kind = gpu3d::Fx::Kind(k);
            const bool line = k <= 1 || (k >= 5 && k <= 8);
            const float x = 230.0f + float(k % 4) * 140.0f, y = 290.0f + float(k / 4) * 130.0f;
            f.a[0] = x; f.a[1] = y; f.a[2] = 45;
            f.b[0] = line ? x + 110 : x; f.b[1] = line ? y - 50 : y; f.b[2] = 45;
            f.ra = f.rb = line ? 6.0f : 34.0f;
            for (int c = 0; c < 3; c++) f.rgb[c] = rgb[k][c];
            f.age = ages[k]; f.seed = float(k);
            fx.items.push_back(f);
        }
        gpu3d::FxLight l;
        l.a[0] = l.b[0] = 420; l.a[1] = l.b[1] = 420; l.a[2] = l.b[2] = 40; l.reach = 160; l.rgb[0] = 0.2f; l.rgb[1] = 1; l.rgb[2] = 0.3f;
        fx.lights.push_back(l);
        gpu3d::FxHaze hz;
        hz.a[0] = 250; hz.a[1] = 330; hz.a[2] = 40; hz.b[0] = 700; hz.b[1] = 330; hz.b[2] = 40; hz.radius = 40; hz.strength = 6;
        fx.haze.push_back(hz);
        gpu->Begin(w, h, 2, gen);
        scene.Draw(*gpu, cam);
        gpu->SetFx(fx);
        const bool b = gpu->Finish(lit.data());
        size_t changed = 0;
        for (size_t i = 0; i < plain.size(); i++) changed += (plain[i] & 0xFFFFFF) != (lit[i] & 0xFFFFFF);
        const double pct = 100.0 * double(changed) / double(plain.size());
        const bool ok = a && b && pct > 3.0 && pct < 90.0;
        std::printf("%s: 3D effects: %.2f%% of pixels changed\n", ok ? "ok" : "FAILED", pct);
        if (!ok) failed++;
        if (!folder.empty())
        {
            WriteBmp(folder + "/fx-off.bmp", plain, w, h);
            WriteBmp(folder + "/fx-on.bmp", lit, w, h);
        }
    }
    // (the owner: "bright and vivid effects stop drawing if there are more than about 5") a shape far down a long list
    // is drawn as one alone is: the uniform blocks SDL_GPU binds are 4 KB at most
    {
        r3d::Camera cam;
        cam.x = 480; cam.y = 800; cam.z = 330; cam.yaw = 270; cam.pitch = 38; cam.fov = 70;
        const int w = 480, h = 320;
        auto draw = [&](int before, std::vector<uint32_t>& px) {
            gpu3d::FxScene fx;
            gpu3d::Fx f;
            f.kind = gpu3d::Fx::Glow;
            f.a[0] = f.b[0] = 480; f.a[1] = f.b[1] = 400; f.a[2] = f.b[2] = 60;
            f.ra = f.rb = 40;
            f.strength = 0;
            for (int k = 0; k < before; k++) fx.items.push_back(f);
            f.strength = 1;
            fx.items.push_back(f);
            px.assign(size_t(w) * size_t(h), 0);
            gpu->Begin(w, h, 1, gen);
            scene.Draw(*gpu, cam);
            gpu->SetFx(fx);
            return gpu->Finish(px.data());
        };
        std::vector<uint32_t> alone, late;
        const bool a = draw(0, alone), b = draw(300, late);
        const bool ok = a && b && alone == late;
        std::printf("%s: 3D effects: the 301st shape drawn as the 1st\n", ok ? "ok" : "FAILED");
        if (!ok) failed++;
    }
    gpu3d::Painter::Shutdown();
    SDL_Quit();
    std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed ? 1 : 0;
}
