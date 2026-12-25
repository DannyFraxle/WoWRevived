// ScaleFX, Copyright (c) 2016 Sp00kyFox - ScaleFX@web.de. MIT licence (its text in readme/THIRD-PARTY.txt).
// Ported from libretro/slang-shaders edge-smoothing/scalefx (passes 0 to 4), with the shaders' own defaults:
// threshold 0.50, filter AA on, filter corners on. The names are the shaders'.
#include "core/ScaleFx.h"
#include "core/RowPool.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace wow
{
    namespace
    {
        constexpr float Threshold = 0.5f;

        // http://www.compuphase.com/cmetric.htm, the colours 0 to 1
        float Dist(uint32_t p, uint32_t q)
        {
            if (((p ^ q) & 0xFFFFFFu) == 0) return 0;
            constexpr float k = 1.0f / 255.0f;
            const float pr = float((p >> 16) & 255) * k, qr = float((q >> 16) & 255) * k;
            const float r = 0.5f * (pr + qr);
            const float dr = pr - qr;
            const float dg = float(int((p >> 8) & 255) - int((q >> 8) & 255)) * k;
            const float db = float(int(p & 255) - int(q & 255)) * k;
            return std::sqrt((2 + r) * dr * dr + 4 * dg * dg + (3 - r) * db * db) / 3;
        }

        // corner strength
        float Str(float d, float ax, float ay, float bx, float by)
        {
            const float product = ax * ay;
            if (product == 0 || d >= Threshold) return 0;
            const float diff = ax - ay;
            const float weight1 = (Threshold - d) / Threshold;
            const float weight2 = std::clamp((1 - d) + (std::min(ax, bx) + ax > std::min(ay, by) + ay ? diff : -diff), 0.0f, 1.0f);
            return weight1 * weight2 * product;
        }

        // corner dominance at junctions: twice the middle of each of the four less its two sides
        struct Junction
        {
            float s[4];     // jS: each one's own strength
            float d[4];     // jD: its dominance
            void Set(int i, float own, float left, float middle, float right) { s[i] = own; d[i] = 2 * middle - (left + right); }
            // majority vote for ambiguous dominance junctions
            bool Wins(int i) const
            {
                const float v = d[i], after = d[(i + 1) & 3], across = d[(i + 2) & 3], before = d[(i + 3) & 3];
                return v > 0 && ((after <= 0 && before <= 0) || v + across > after + before);
            }
        };

        // pass 3's bools: corners, horizontal and vertical edges, orientation, x y z w
        struct Bits
        {
            bool x, y, z, w;
            Bits(unsigned v, int at) : x((v >> at) & 1), y((v >> (at + 1)) & 1), z((v >> (at + 2)) & 1), w((v >> (at + 3)) & 1) {}
        };
    }

    ScaleFx::ScaleFx(int threads)
    {
        // (one set of threads between those made with 0: the screen's and the game's enlargements, one at a time)
        pool = threads <= 0 ? RowPool::Shared() : std::make_shared<RowPool>(threads);
    }

    ScaleFx::~ScaleFx() = default;

    size_t ScaleFx::Changed(const uint32_t* source, int w, int h) const
    {
        const size_t size = size_t(w) * size_t(h);
        if (w != width || h != height) return size;
        size_t n = 0;
        for (size_t i = 0; i < size; i++) n += source[i] != last[i];
        return n;
    }

    const uint32_t* ScaleFx::Apply(const uint32_t* source, int w, int h)
    {
        if (!source || w <= 0 || h <= 0) return nullptr;
        const size_t size = size_t(w) * size_t(h);
        const bool fresh = w != width || h != height;
        if (fresh)
        {
            width = w;
            height = h;
            last.assign(size, 0);
            out.assign(size * Scale * Scale, 0);
            metric.assign(size, {});
            strength.assign(size, {});
            edges.assign(size, 0);
            varies.assign(size, 0);
        }

        // The rows that changed. A source row reaches no further than these: the metric its own row and the one
        // above, the strengths and junctions one row each way, the levels three, the last pass two. So a row of the
        // result is stale only if a source row within Reach of it changed.
        constexpr int Reach = 8;
        std::vector<uint8_t> changed(size_t(h), 0);
        std::vector<int> first(size_t(h), w), past(size_t(h), 0);      // each row's changed columns
        bool any = false;
        for (int y = 0; y < h; y++)
        {
            const uint32_t* row = source + size_t(y) * size_t(w);
            uint32_t* kept = last.data() + size_t(y) * size_t(w);
            if (!fresh && std::memcmp(row, kept, size_t(w) * 4) == 0) continue;
            int a = 0, b = w;
            if (!fresh)
            {
                while (row[a] == kept[a]) a++;
                while (row[b - 1] == kept[b - 1]) b--;
            }
            first[size_t(y)] = a;
            past[size_t(y)] = b;
            std::memcpy(kept, row, size_t(w) * 4);
            changed[size_t(y)] = 1;
            any = true;
        }
        if (!any) return out.data();

        // the rows within Reach of a changed one
        // and in each, the columns within Reach of those changed near it: a counter moving redoes its own patch,
        // not the whole width of the map
        std::vector<int> rows;
        std::vector<int> from(size_t(h), w), upto(size_t(h), 0);
        for (int y = 0, to = -1, k = 0; y < h; y++)
        {
            for (; k < h && k <= y + Reach; k++) if (changed[size_t(k)]) to = k + Reach;
            if (y > to) continue;
            rows.push_back(y);
            for (int j = std::max(0, y - Reach); j <= std::min(h - 1, y + Reach); j++)
            {
                from[size_t(y)] = std::min(from[size_t(y)], std::max(0, first[size_t(j)] - Reach));
                upto[size_t(y)] = std::max(upto[size_t(y)], past[size_t(j)] ? std::min(w, past[size_t(j)] + Reach) : 0);
            }
        }

        const uint32_t* src = last.data();
        // past the picture's edge, its edge again (as a clamped sampler)
        auto at = [w, h](int x, int y) { return size_t(std::clamp(y, 0, h - 1)) * size_t(w) + size_t(std::clamp(x, 0, w - 1)); };
        auto pass = [&](const std::function<void(int)>& row) {
            pool->For(int(rows.size()), [&](int i) { row(rows[size_t(i)]); });
        };

        // pass 0: the metric
        pass([&](int y) {
            for (int x = from[size_t(y)]; x < upto[size_t(y)]; x++)
            {
                const uint32_t E = src[at(x, y)];
                const Metric m = { Dist(E, src[at(x - 1, y - 1)]), Dist(E, src[at(x, y - 1)]),
                                   Dist(E, src[at(x + 1, y - 1)]), Dist(E, src[at(x + 1, y)]) };
                metric[at(x, y)] = m;
                varies[at(x, y)] = m.a != 0 || m.b != 0 || m.c != 0 || m.f != 0;
            }
        });

        // Flat all round (most of a menu): its corners' strengths are 0, so it wins no junction and has no edge
        // direction either; passes 1 and 2 leave it at 0 without working them out
        auto flat = [&](int x, int y) {
            unsigned v = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) v |= varies[at(x + i, y + j)];
            return v == 0;
        };

        // pass 1: the strength of the interpolation candidates
        pass([&](int y) {
            for (int x = from[size_t(y)]; x < upto[size_t(y)]; x++)
            {
                if (flat(x, y)) { strength[at(x, y)] = {}; continue; }
                const Metric &A = metric[at(x - 1, y - 1)], &B = metric[at(x, y - 1)];
                const Metric &D = metric[at(x - 1, y)], &E = metric[at(x, y)], &F = metric[at(x + 1, y)];
                const Metric &G = metric[at(x - 1, y + 1)], &H = metric[at(x, y + 1)], &I = metric[at(x + 1, y + 1)];
                strength[at(x, y)] = { Str(D.c, D.f, E.b, A.f, D.b), Str(F.a, E.f, E.b, B.f, F.b),
                                       Str(H.c, E.f, H.b, H.f, I.b), Str(H.a, D.f, H.b, G.f, G.b) };
            }
        });

        // pass 2: the ambiguous corners at the junctions, and the edges' directions
        pass([&](int y) {
            for (int x = from[size_t(y)]; x < upto[size_t(y)]; x++)
            {
                if (flat(x, y)) { edges[at(x, y)] = 0; continue; }
                const Metric &A = metric[at(x - 1, y - 1)], &B = metric[at(x, y - 1)];
                const Metric &D = metric[at(x - 1, y)], &E = metric[at(x, y)], &F = metric[at(x + 1, y)];
                const Metric &G = metric[at(x - 1, y + 1)], &H = metric[at(x, y + 1)], &I = metric[at(x + 1, y + 1)];
                const Strength &As = strength[at(x - 1, y - 1)], &Bs = strength[at(x, y - 1)], &Cs = strength[at(x + 1, y - 1)];
                const Strength &Ds = strength[at(x - 1, y)], &Es = strength[at(x, y)], &Fs = strength[at(x + 1, y)];
                const Strength &Gs = strength[at(x - 1, y + 1)], &Hs = strength[at(x, y + 1)], &Is = strength[at(x + 1, y + 1)];

                Junction jx, jy, jz, jw;
                jx.Set(0, As.z, As.y, As.z, As.w); jx.Set(1, Bs.w, Bs.z, Bs.w, Bs.x); jx.Set(2, Es.x, Es.w, Es.x, Es.y); jx.Set(3, Ds.y, Ds.x, Ds.y, Ds.z);
                jy.Set(0, Bs.z, Bs.y, Bs.z, Bs.w); jy.Set(1, Cs.w, Cs.z, Cs.w, Cs.x); jy.Set(2, Fs.x, Fs.w, Fs.x, Fs.y); jy.Set(3, Es.y, Es.x, Es.y, Es.z);
                jz.Set(0, Es.z, Es.y, Es.z, Es.w); jz.Set(1, Fs.w, Fs.z, Fs.w, Fs.x); jz.Set(2, Is.x, Is.w, Is.x, Is.y); jz.Set(3, Hs.y, Hs.x, Hs.y, Hs.z);
                jw.Set(0, Ds.z, Ds.y, Ds.z, Ds.w); jw.Set(1, Es.w, Es.z, Es.w, Es.x); jw.Set(2, Hs.x, Hs.w, Hs.x, Hs.y); jw.Set(3, Gs.y, Gs.x, Gs.y, Gs.z);

                bool vx[4], vy[4], vz[4], vw[4];
                for (int i = 0; i < 4; i++) { vx[i] = jx.Wins(i); vy[i] = jy.Wins(i); vz[i] = jz.Wins(i); vw[i] = jw.Wins(i); }

                // strength put in without making new contradictions
                const bool rx = vx[2] || (!vx[1] && !vx[3] && jx.s[2] > 0 && (vx[0] || jx.s[0] + jx.s[2] > jx.s[1] + jx.s[3]));
                const bool ry = vy[3] || (!vy[2] && !vy[0] && jy.s[3] > 0 && (vy[1] || jy.s[1] + jy.s[3] > jy.s[0] + jy.s[2]));
                const bool rz = vz[0] || (!vz[3] && !vz[1] && jz.s[0] > 0 && (vz[2] || jz.s[0] + jz.s[2] > jz.s[1] + jz.s[3]));
                const bool rw = vw[1] || (!vw[0] && !vw[2] && jw.s[1] > 0 && (vw[3] || jw.s[1] + jw.s[3] > jw.s[0] + jw.s[2]));

                // single pixel and end of line
                const bool res[4] = { rx && (vx[2] || !(rw && ry)), ry && (vy[3] || !(rx && rz)),
                                      rz && (vz[0] || !(ry && rw)), rw && (vw[1] || !(rz && rx)) };

                // necessary but not sufficient for orthogonal edges
                auto clear = [](float cx, float cy, float ax, float ay, float bx, float by) {
                    return cx >= std::max(std::min(ax, ay), std::min(bx, by)) && cy >= std::max(std::min(ax, by), std::min(bx, ay));
                };
                const bool clr[4] = { clear(D.c, E.a, D.f, E.b, A.f, D.b), clear(F.a, E.c, E.f, E.b, B.f, F.b),
                                      clear(H.c, I.a, E.f, H.b, H.f, I.b), clear(H.a, G.c, D.f, H.b, G.f, G.b) };
                const float hs[4] = { std::min(D.f, A.f), std::min(E.f, B.f), std::min(E.f, H.f), std::min(D.f, G.f) };
                const float vs[4] = { std::min(E.b, D.b), std::min(E.b, F.b), std::min(H.b, I.b), std::min(H.b, G.b) };
                const float h2[4] = { D.f, E.f, E.f, D.f };
                const float v2[4] = { E.b, E.b, H.b, H.b };

                unsigned bits = 0;
                for (int i = 0; i < 4; i++)
                {
                    if (res[i]) bits |= 1u << i;
                    if (hs[i] < vs[i] && clr[i]) bits |= 1u << (4 + i);
                    if (hs[i] > vs[i] && clr[i]) bits |= 1u << (8 + i);
                    if (hs[i] + h2[i] > vs[i] + v2[i]) bits |= 1u << (12 + i);
                }
                edges[at(x, y)] = uint16_t(bits);
            }
        });

        // passes 3 and 4: the level of each edge, and the pixel each of the nine takes
        pass([&](int y) {
            uint32_t* to[3];
            for (int k = 0; k < 3; k++) to[k] = out.data() + size_t(y * 3 + k) * size_t(w) * 3;
            for (int x = from[size_t(y)]; x < upto[size_t(y)]; x++)
            {
                const uint32_t centre = src[at(x, y)];
                const unsigned e = edges[at(x, y)];
                // no corner and no edge here: every level below is false, so all nine are the pixel itself
                if (!(e & 0x0FFF))
                {
                    for (int k = 0; k < 3; k++) for (int i = 0; i < 3; i++) to[k][x * 3 + i] = centre;
                    continue;
                }
                const unsigned d = edges[at(x - 1, y)], d0 = edges[at(x - 2, y)], d1 = edges[at(x - 3, y)];
                const unsigned f = edges[at(x + 1, y)], f0 = edges[at(x + 2, y)], f1 = edges[at(x + 3, y)];
                const unsigned b = edges[at(x, y - 1)], b0 = edges[at(x, y - 2)], b1 = edges[at(x, y - 3)];
                const unsigned hh = edges[at(x, y + 1)], h0 = edges[at(x, y + 2)], h1 = edges[at(x, y + 3)];

                const Bits Ec(e, 0), Eh(e, 4), Ev(e, 8), Eo(e, 12);
                const Bits Dc(d, 0), Dh(d, 4), Do(d, 12), D0c(d0, 0), D0h(d0, 4), D1h(d1, 4);
                const Bits Fc(f, 0), Fh(f, 4), Fo(f, 12), F0c(f0, 0), F0h(f0, 4), F1h(f1, 4);
                const Bits Bc(b, 0), Bv(b, 8), Bo(b, 12), B0c(b0, 0), B0v(b0, 8), B1v(b1, 8);
                const Bits Hc(hh, 0), Hv(hh, 8), Ho(hh, 12), H0c(h0, 0), H0v(h0, 8), H1v(h1, 8);

                // level 1 corners
                const bool l1x = Ec.x, l1y = Ec.y, l1z = Ec.z, l1w = Ec.w;     // (filter corners on)
                // level 2 mids (left, right / up, down)
                const bool l2x0 = Ec.x && Eh.y && Dc.z, l2x1 = Ec.y && Eh.x && Fc.w;
                const bool l2y0 = Ec.y && Ev.z && Bc.w, l2y1 = Ec.z && Ev.y && Hc.x;
                const bool l2z0 = Ec.w && Eh.z && Dc.y, l2z1 = Ec.z && Eh.w && Fc.x;
                const bool l2w0 = Ec.x && Ev.w && Bc.z, l2w1 = Ec.w && Ev.x && Hc.y;
                // level 3 corners (horizontal, vertical)
                const bool l3x0 = l2x1 && Dh.y && Dh.x && Fh.z, l3x1 = l2w1 && Bv.w && Bv.x && Hv.z;
                const bool l3y0 = l2x0 && Fh.x && Fh.y && Dh.w, l3y1 = l2y1 && Bv.z && Bv.y && Hv.w;
                const bool l3z0 = l2z0 && Fh.w && Fh.z && Dh.x, l3z1 = l2y0 && Hv.y && Hv.z && Bv.x;
                const bool l3w0 = l2z1 && Dh.z && Dh.w && Fh.y, l3w1 = l2w0 && Hv.x && Hv.w && Bv.y;
                // level 4 corners
                const bool l4x0 = Dc.x && Dh.y && Eh.x && Eh.y && Fh.x && Fh.y && D0c.z && D0h.w;
                const bool l4x1 = Bc.x && Bv.w && Ev.x && Ev.w && Hv.x && Hv.w && B0c.z && B0v.y;
                const bool l4y0 = Fc.y && Fh.x && Eh.y && Eh.x && Dh.y && Dh.x && F0c.w && F0h.z;
                const bool l4y1 = Bc.y && Bv.z && Ev.y && Ev.z && Hv.y && Hv.z && B0c.w && B0v.x;
                const bool l4z0 = Fc.z && Fh.w && Eh.z && Eh.w && Dh.z && Dh.w && F0c.x && F0h.y;
                const bool l4z1 = Hc.z && Hv.y && Ev.z && Ev.y && Bv.z && Bv.y && H0c.x && H0v.w;
                const bool l4w0 = Dc.w && Dh.z && Eh.w && Eh.z && Fh.w && Fh.z && D0c.y && D0h.x;
                const bool l4w1 = Hc.w && Hv.x && Ev.w && Ev.x && Bv.w && Bv.x && H0c.y && H0v.z;
                // level 5 mids
                const bool l5x0 = l4x0 && F0h.x && F0h.y && D1h.z && D1h.w, l5x1 = l4y0 && D0h.y && D0h.x && F1h.w && F1h.z;
                const bool l5y0 = l4y1 && H0v.y && H0v.z && B1v.w && B1v.x, l5y1 = l4z1 && B0v.z && B0v.y && H1v.x && H1v.w;
                const bool l5z0 = l4w0 && F0h.w && F0h.z && D1h.y && D1h.x, l5z1 = l4z0 && D0h.z && D0h.w && F1h.x && F1h.y;
                const bool l5w0 = l4x1 && H0v.x && H0v.w && B1v.z && B1v.y, l5w1 = l4w1 && B0v.w && B0v.x && H1v.y && H1v.z;
                // level 6 corners
                const bool l6x0 = l5x1 && D1h.y && D1h.x, l6x1 = l5w1 && B1v.w && B1v.x;
                const bool l6y0 = l5x0 && F1h.x && F1h.y, l6y1 = l5y1 && B1v.z && B1v.y;
                const bool l6z0 = l5z0 && F1h.w && F1h.z, l6z1 = l5y0 && H1v.y && H1v.z;
                const bool l6w0 = l5z1 && D1h.z && D1h.w, l6w1 = l5w0 && H1v.x && H1v.w;

                // which pixel: 0 E, 1 D, 2 D0, 3 F, 4 F0, 5 B, 6 B0, 7 H, 8 H0
                const int crnX = (l1x && Eo.x) || (l3x0 && Eo.y) || (l4x0 && Do.x) || (l6x0 && Fo.y) ? 5
                    : l1x || (l3x1 && !Eo.w) || (l4x1 && !Bo.x) || (l6x1 && !Ho.w) ? 1
                    : l3x0 ? 3 : l3x1 ? 7 : l4x0 ? 2 : l4x1 ? 6 : l6x0 ? 4 : l6x1 ? 8 : 0;
                const int crnY = (l1y && Eo.y) || (l3y0 && Eo.x) || (l4y0 && Fo.y) || (l6y0 && Do.x) ? 5
                    : l1y || (l3y1 && !Eo.z) || (l4y1 && !Bo.y) || (l6y1 && !Ho.z) ? 3
                    : l3y0 ? 1 : l3y1 ? 7 : l4y0 ? 4 : l4y1 ? 6 : l6y0 ? 2 : l6y1 ? 8 : 0;
                const int crnZ = (l1z && Eo.z) || (l3z0 && Eo.w) || (l4z0 && Fo.z) || (l6z0 && Do.w) ? 7
                    : l1z || (l3z1 && !Eo.y) || (l4z1 && !Ho.z) || (l6z1 && !Bo.y) ? 3
                    : l3z0 ? 1 : l3z1 ? 5 : l4z0 ? 4 : l4z1 ? 8 : l6z0 ? 2 : l6z1 ? 6 : 0;
                const int crnW = (l1w && Eo.w) || (l3w0 && Eo.z) || (l4w0 && Do.w) || (l6w0 && Fo.z) ? 7
                    : l1w || (l3w1 && !Eo.x) || (l4w1 && !Ho.w) || (l6w1 && !Bo.x) ? 1
                    : l3w0 ? 3 : l3w1 ? 5 : l4w0 ? 2 : l4w1 ? 8 : l6w0 ? 4 : l6w1 ? 6 : 0;

                const int midX = (l2x0 && Eo.x) || (l2x1 && Eo.y) || (l5x0 && Do.x) || (l5x1 && Fo.y) ? 5
                    : l2x0 ? 1 : l2x1 ? 3 : l5x0 ? 2 : l5x1 ? 4
                    : Ec.x && Dc.z && Ec.y && Fc.w ? (Eo.x ? Eo.y ? 5 : 3 : 1) : 0;
                const int midY = (l2y0 && !Eo.y) || (l2y1 && !Eo.z) || (l5y0 && !Bo.y) || (l5y1 && !Ho.z) ? 3
                    : l2y0 ? 5 : l2y1 ? 7 : l5y0 ? 6 : l5y1 ? 8
                    : Ec.y && Bc.w && Ec.z && Hc.x ? (!Eo.y ? !Eo.z ? 3 : 7 : 5) : 0;
                const int midZ = (l2z0 && Eo.w) || (l2z1 && Eo.z) || (l5z0 && Do.w) || (l5z1 && Fo.z) ? 7
                    : l2z0 ? 1 : l2z1 ? 3 : l5z0 ? 2 : l5z1 ? 4
                    : Ec.z && Fc.x && Ec.w && Dc.y ? (Eo.z ? Eo.w ? 7 : 1 : 3) : 0;
                const int midW = (l2w0 && !Eo.x) || (l2w1 && !Eo.w) || (l5w0 && !Bo.x) || (l5w1 && !Ho.w) ? 1
                    : l2w0 ? 5 : l2w1 ? 7 : l5w0 ? 6 : l5w1 ? 8
                    : Ec.w && Hc.y && Ec.x && Bc.z ? (!Eo.w ? !Eo.x ? 1 : 5 : 7) : 0;

                const uint32_t take[9] = { centre, src[at(x - 1, y)], src[at(x - 2, y)], src[at(x + 1, y)], src[at(x + 2, y)],
                                           src[at(x, y - 1)], src[at(x, y - 2)], src[at(x, y + 1)], src[at(x, y + 2)] };
                const int i = x * 3;
                to[0][i] = take[crnX]; to[0][i + 1] = take[midX]; to[0][i + 2] = take[crnY];
                to[1][i] = take[midW]; to[1][i + 1] = centre;     to[1][i + 2] = take[midY];
                to[2][i] = take[crnW]; to[2][i + 1] = take[midZ]; to[2][i + 2] = take[crnZ];
            }
        });
        return out.data();
    }
    std::vector<uint8_t> ScaleIndexed(const uint8_t* source, int w, int h, const uint32_t* palette)
    {
        constexpr uint32_t Through = 0x00FF00FFu;
        std::vector<uint32_t> colours(size_t(w) * size_t(h));
        for (size_t i = 0; i < colours.size(); i++) colours[i] = source[i] ? palette[source[i]] & 0xFFFFFFu : Through;
        ScaleFx fx;
        const uint32_t* big = fx.Apply(colours.data(), w, h);
        std::vector<uint8_t> out(colours.size() * 9);
        // the places ScaleFX takes from: the pixel itself, then one and two each way along the row and the column
        static constexpr int From[9][2] = { { 0, 0 }, { -1, 0 }, { -2, 0 }, { 1, 0 }, { 2, 0 }, { 0, -1 }, { 0, -2 }, { 0, 1 }, { 0, 2 } };
        for (int y = 0; y < h * 3; y++)
            for (int x = 0; x < w * 3; x++)
            {
                const uint32_t c = big[size_t(y) * size_t(w) * 3 + size_t(x)];
                uint8_t index = source[size_t(y / 3) * size_t(w) + size_t(x / 3)];
                for (const auto& d : From)
                {
                    const size_t at = size_t(std::clamp(y / 3 + d[1], 0, h - 1)) * size_t(w) + size_t(std::clamp(x / 3 + d[0], 0, w - 1));
                    if (colours[at] == c) { index = source[at]; break; }
                }
                out[size_t(y) * size_t(w) * 3 + size_t(x)] = index;
            }
        return out;
    }

}
