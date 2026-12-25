// core/ScaleFx: flat pictures and straight edges stay as they are, a slope is smoothed, only the source's own pixels
// come out, and a picture redone after a change is the same as one made from the start.
#include "Test.h"
#include "core/Dedither.h"
#include "core/ScaledMap.h"
#include "core/SharpMask.h"
#include "core/FramePacer.h"
#include "core/ScaleFx.h"
#include "frontend/PanelLayer.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <set>
#include <vector>

using namespace wow;

namespace
{
    constexpr uint32_t White = 0x00FFFFFFu, Black = 0x00000000u;

    std::vector<uint32_t> Blocks(const std::vector<uint32_t>& src, int w, int h)
    {
        std::vector<uint32_t> out(size_t(w) * size_t(h) * 9);
        for (int y = 0; y < h * 3; y++)
            for (int x = 0; x < w * 3; x++) out[size_t(y) * size_t(w) * 3 + size_t(x)] = src[size_t(y / 3) * size_t(w) + size_t(x / 3)];
        return out;
    }
    std::vector<uint32_t> Run(ScaleFx& fx, const std::vector<uint32_t>& src, int w, int h)
    {
        const uint32_t* p = fx.Apply(src.data(), w, h);
        return std::vector<uint32_t>(p, p + size_t(w) * size_t(h) * 9);
    }
    // a few colours in shapes (noise alone has few edges ScaleFX takes up)
    std::vector<uint32_t> Shapes(int w, int h, unsigned seed)
    {
        std::mt19937 rng(seed);
        const uint32_t colours[] = { Black, White, 0x00C02020u, 0x002040C0u, 0x5A01FE02u };
        std::vector<uint32_t> p(size_t(w) * size_t(h), Black);
        for (int n = 0; n < 40; n++)
        {
            const int cx = int(rng() % unsigned(w)), cy = int(rng() % unsigned(h)), r = 1 + int(rng() % 9);
            const uint32_t c = colours[rng() % 5];
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) if (std::abs(x - cx) + std::abs(y - cy) <= r) p[size_t(y) * size_t(w) + size_t(x)] = c;
        }
        return p;
    }
}

TEST("scalefx: flat and straight-edged pictures are only enlarged")
{
    ScaleFx fx(1);
    const int w = 12, h = 10;
    std::vector<uint32_t> flat(w * h, 0x00336699u);
    CHECK(Run(fx, flat, w, h) == Blocks(flat, w, h));
    std::vector<uint32_t> half(w * h, Black);
    for (int y = 0; y < h; y++) for (int x = 6; x < w; x++) half[size_t(y * w + x)] = White;
    CHECK(Run(fx, half, w, h) == Blocks(half, w, h));
}

TEST("scalefx: a diagonal edge is smoothed")
{
    ScaleFx fx(1);
    const int w = 16, h = 16;
    std::vector<uint32_t> p(w * h, Black);
    for (int y = 0; y < h; y++) for (int x = 0; x <= y; x++) p[size_t(y * w + x)] = White;
    const auto out = Run(fx, p, w, h);
    CHECK(out != Blocks(p, w, h));
    // the step's outer corner is cut: the white pixel (8, 8)'s top right ninth takes the black beside it
    CHECK_EQ(out[size_t(8 * 3) * size_t(w * 3) + size_t(8 * 3 + 2)], Black);
}

TEST("scalefx: only the source's own pixels come out, all 32 bits")
{
    ScaleFx fx(3);
    const int w = 61, h = 47;
    const auto p = Shapes(w, h, 7);
    const std::set<uint32_t> in(p.begin(), p.end());
    for (uint32_t v : Run(fx, p, w, h)) REQUIRE(in.count(v) == 1);
}

TEST("scalefx: a changed picture redone is as one made afresh, on any number of threads")
{
    const int w = 80, h = 90;
    ScaleFx kept(4), one(1);
    auto p = Shapes(w, h, 1);
    CHECK(Run(kept, p, w, h) == Run(one, p, w, h));
    std::mt19937 rng(3);
    const auto other = Shapes(w, h, 2);
    for (int n = 0; n < 30; n++)
    {
        // a patch of another picture put in
        const int x0 = int(rng() % unsigned(w - 8)), y0 = int(rng() % unsigned(h - 4)), rows = 1 + int(rng() % 4);
        for (int y = y0; y < y0 + rows; y++) for (int x = x0; x < x0 + 8; x++) p[size_t(y * w + x)] = other[size_t(y * w + x)];
        ScaleFx fresh(1);
        REQUIRE(Run(kept, p, w, h) == Run(fresh, p, w, h));
    }
}

TEST("dedither: a close checkerboard is evened out, strong edges and the key colour stay")
{
    const int w = 16, h = 12;
    std::vector<uint32_t> p(w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) p[size_t(y * w + x)] = x >= 8 ? ((y < 6) ? White : 0x5A01FE02u) : ((x + y) & 1 ? 0x00808080u : 0x00686898u);
    for (int strength = 1; strength <= 2; strength++)
    {
        Dedither d(1);
        const uint32_t* out = d.Apply(p.data(), w, h, strength);
        const int a = int(out[3 * w + 3] & 255), b = int(out[3 * w + 4] & 255);
        CHECK(std::abs(a - b) < 16);                    // (0x80 and 0x98 before)
        for (int y = 0; y < h; y++)
            for (int x = 8; x < w; x++) REQUIRE(out[y * w + x] == p[size_t(y * w + x)]);
    }
}

TEST("dedither: a changed picture redone is as one made afresh")
{
    const int w = 60, h = 50;
    auto p = Shapes(w, h, 4);
    Dedither kept(4);
    for (int n = 0; n < 20; n++)
    {
        for (int x = 5; x < 30; x++) p[size_t((n * 7 % h) * w + x)] = 0x00101010u * uint32_t(n % 3);
        const int strength = n < 10 ? 2 : 1;
        Dedither fresh(1);
        const uint32_t* a = kept.Apply(p.data(), w, h, strength);
        const uint32_t* b = fresh.Apply(p.data(), w, h, strength);
        REQUIRE(std::equal(a, a + w * h, b));
    }
}

TEST("sharp mask: an icon's pixels are left by the dedithering, painted-over ones aren't put back")
{
    const int w = 16, h = 16;
    std::vector<uint32_t> frame(w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) frame[size_t(y * w + x)] = (x + y) & 1 ? 0x00808080u : 0x00686898u;
    SharpMask mask;
    mask.Set(true);
    mask.Begin(frame.data(), w, h);
    mask.Note(frame.data(), 5 * w + 5);
    mask.Note(frame.data(), 9 * w + 9);
    frame[9 * w + 9] = 0x00707070u;                 // painted over since
    Dedither d(1);
    const uint32_t* even = d.Apply(frame.data(), w, h, 2);
    std::vector<uint32_t> shown(even, even + frame.size());
    mask.Restore(shown.data(), frame.data());
    CHECK_EQ(shown[5 * w + 5], frame[5 * w + 5]);
    CHECK_EQ(shown[9 * w + 9], even[9 * w + 9]);
    CHECK(shown[5 * w + 6] != frame[5 * w + 6]);
}

TEST("scalefx: a small patch changed gives the same picture as doing the whole again")
{
    const int w = 96, h = 64;
    std::vector<uint32_t> source(w * h);
    uint32_t seed = 7;
    for (auto& p : source) { seed = seed * 1103515245u + 12345u; p = (seed >> 16 & 3) * 0x00404040u; }
    ScaleFx kept(1);
    kept.Apply(source.data(), w, h);
    for (int round = 0; round < 40; round++)
    {
        seed = seed * 1103515245u + 12345u;
        const int x = int((seed >> 8) % w), y = int((seed >> 20) % h);
        for (int j = y; j < std::min(h, y + 3); j++)
            for (int i = x; i < std::min(w, x + 3); i++) { seed = seed * 1103515245u + 12345u; source[size_t(j * w + i)] = (seed >> 16 & 3) * 0x00404040u; }
        const uint32_t* patched = kept.Apply(source.data(), w, h);
        ScaleFx again(1);
        REQUIRE(std::equal(patched, patched + source.size() * 9, again.Apply(source.data(), w, h)));
    }
}

TEST("scalefx: the pixels changed since last time are counted")
{
    std::vector<uint32_t> source(8 * 8, 0x00102030u);
    ScaleFx fx(1);
    CHECK_EQ(fx.Changed(source.data(), 8, 8), size_t(64));
    fx.Apply(source.data(), 8, 8);
    CHECK_EQ(fx.Changed(source.data(), 8, 8), size_t(0));
    source[10] ^= 1;
    CHECK_EQ(fx.Changed(source.data(), 8, 8), size_t(1));
}

TEST("scaled map: the atlas shows where nothing lies over it, black beyond the map")
{
    const int mw = 4, mh = 4, vw = 4, vh = 4;
    std::vector<uint32_t> atlas(mw * mh * 9, 0xFF102030u), over(vw * vh * 9, ScaledMap::Clear);
    over[0] = 0xFFFFFFFFu;
    ScaledMap m;
    m.atlas = atlas.data();
    m.mapW = mw; m.mapH = mh;
    m.over = over.data();
    m.viewW = vw; m.viewH = vh;
    m.left = -1;
    CHECK_EQ(m.At(0, 0), 0xFFFFFFFFu);
    CHECK_EQ(m.At(1, 0), 0xFF000000u);
    CHECK_EQ(m.At(3, 0), 0xFF102030u);
    std::vector<uint32_t> out(8 * 8);
    m.Draw(out.data(), 8, 8);
    CHECK_EQ(out[7 * 8 + 7], 0xFF102030u);
}

TEST("frame pacer: frames made in bursts at the screen's rate move on evenly, and keep to the clock")
{
    const uint64_t refresh = 6944444;
    FramePacer pacer;
    for (int i = 0; i < 400; i++) pacer.Step(refresh, refresh);
    uint64_t real = 0, moved = 0;
    for (int i = 0; i < 1000; i++)
    {
        const uint64_t made = i & 1 ? refresh * 3 / 2 : refresh / 2;
        const uint64_t step = pacer.Step(made, refresh);
        CHECK(step > refresh * 9 / 10 && step < refresh * 11 / 10);
        real += made;
        moved += step;
    }
    CHECK(moved + refresh * 2 > real && real + refresh * 2 > moved);
}

TEST("frame pacer: frames not held to the screen's rate move on by the clock")
{
    FramePacer pacer;
    uint64_t step = 0;
    for (int i = 0; i < 400; i++) step = pacer.Step(33000000, 6944444);
    CHECK_EQ(step, uint64_t(33000000));
    CHECK_EQ(FramePacer().Step(1234, 0), uint64_t(1234));
}

TEST("scalefx: an 8-bit picture upscaled keeps its own indices, see-through and all")
{
    const int w = 8, h = 8;
    std::vector<uint8_t> source(w * h, 0);
    for (int y = 0; y < h; y++) for (int x = 0; x <= y; x++) source[size_t(y * w + x)] = (x + y) & 4 ? 7 : 9;
    uint32_t palette[256] = {};
    palette[7] = 0x00E0E0E0u; palette[9] = 0x00202080u;
    const auto big = ScaleIndexed(source.data(), w, h, palette);
    REQUIRE(big.size() == source.size() * 9);
    for (uint8_t i : big) CHECK(i == 0 || i == 7 || i == 9);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) CHECK_EQ(int(big[size_t((y * 3 + 1) * w * 3 + x * 3 + 1)]), int(source[size_t(y * w + x)]));
}


TEST("panel layer: the 3D view's key is never mixed into a scaled panel's edges")
{
    for (const bool fx : { false, true })
    {
        scaleFxEnlarge = fx;
        std::vector<uint32_t> picture(96 * 60, SceneKey), under, over;
        // panels drawn at half the picture's size (HUD scale 200%) on a picture that is all 3D view
        LayPanels(picture.data(), 96, 60, 48, 30, under, over, [](uint32_t* p, int w, int) {
            for (int y = 5; y < 15; y++)
                for (int x = 7; x < 21; x++) p[y * w + x] = 0xFFFFFFFFu;
        });
        size_t white = 0, other = 0;
        for (const uint32_t c : picture)
        {
            white += c == 0xFFFFFFFFu;
            other += c != 0xFFFFFFFFu && c != SceneKey;
        }
        CHECK(white > 0);
        CHECK(other == 0);
    }
    scaleFxEnlarge = false;
}
