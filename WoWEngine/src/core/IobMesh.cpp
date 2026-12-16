// MODERN (round 547): see IobMesh.h.
#include "core/IobMesh.h"
#include <algorithm>
#include <map>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace wow
{
    namespace
    {
        // the iso projection's two factors (Landscape::ProjectY: 0xB4B10D5D and 0x2C3E63FB)
        const double ProjA = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0;     // 0.7071
        const double ProjB = double(0x2C3E63FB) / 4294967296.0 * 4.0;                // 0.6913

        // least squares for four unknowns (the normal equations, a little ridge so a flat model still solves)
        struct Solver4
        {
            double n[4][4] = {}, b[4] = {};
            void Add(const double r[4], double v)
            {
                for (int i = 0; i < 4; i++) { b[i] += r[i] * v; for (int j = 0; j < 4; j++) n[i][j] += r[i] * r[j]; }
            }
            bool Solve(double out[4]) const
            {
                double a[4][5];
                for (int i = 0; i < 4; i++) { for (int j = 0; j < 4; j++) a[i][j] = n[i][j] + (i == j ? 1e-9 : 0); a[i][4] = b[i]; }
                for (int c = 0; c < 4; c++)
                {
                    int p = c;
                    for (int r = c + 1; r < 4; r++) if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
                    if (std::abs(a[p][c]) < 1e-12) return false;
                    for (int k = 0; k < 5; k++) std::swap(a[c][k], a[p][k]);
                    for (int r = 0; r < 4; r++)
                    {
                        if (r == c) continue;
                        const double f = a[r][c] / a[c][c];
                        for (int k = c; k < 5; k++) a[r][k] -= f * a[c][k];
                    }
                }
                for (int i = 0; i < 4; i++) out[i] = a[i][4] / a[i][i];
                return true;
            }
        };

        struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30); bool Empty() const { return x1 < x0; } };

        // the patches' pixels as IobModel::Picture reads them: rows of [skip][run], run bit 7 a repeated byte, [0][0]
        // or the next patch's data the end
        template <class F> void EachPixel(const IobModel& m, F f)
        {
            std::vector<uint32_t> starts;
            for (const IobPatch& p : m.patches) starts.push_back(p.offset);
            std::sort(starts.begin(), starts.end());
            starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
            starts.push_back(uint32_t(m.patchData.size()));
            for (size_t i = 0; i < m.patches.size(); i++)
            {
                const IobPatch& p = m.patches[i];
                if (p.offset >= m.patchData.size()) continue;
                size_t pos = p.offset;
                const size_t end = *std::upper_bound(starts.begin(), starts.end(), p.offset);
                for (int row = 0; pos + 1 < end; row++)
                {
                    const int skip = m.patchData[pos++], run = m.patchData[pos++];
                    if (skip == 0 && run == 0) break;
                    const int count = run & 0x7F;
                    if (run & 0x80)
                    {
                        if (pos >= end) break;
                        const uint8_t c = m.patchData[pos++];
                        for (int k = 0; k < count; k++) f(i, p.x + skip + k, p.y + row, c);
                    }
                    else
                        for (int k = 0; k < count && pos < end; k++) f(i, p.x + skip + k, p.y + row, m.patchData[pos++]);
                }
            }
        }

        void Cross(const double a[3], const double b[3], double o[3])
        {
            o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0];
        }
    }

    namespace
    {
        // the picture as IobModel::Picture lays it out (its origin the least x and y, no more than 0), each patch's
        // pixel box in the patches' own places, and the see-through pixels beside drawn ones filled from them (twice)
        bool MakePicture(const IobModel& m, IndexedImage& pic, std::vector<Box>& boxes, int& minX, int& minY)
        {
            boxes.assign(m.patches.size(), Box{});
            minX = minY = 0;
            int maxX = 0, maxY = 0;
            EachPixel(m, [&](size_t i, int x, int y, uint8_t) {
                Box& b = boxes[i];
                b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x); b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
                minX = std::min(minX, x); minY = std::min(minY, y); maxX = std::max(maxX, x + 1); maxY = std::max(maxY, y + 1);
            });
            pic.width = maxX - minX;
            pic.height = maxY - minY;
            if (pic.width <= 0 || pic.height <= 0) return false;
            pic.pixels.assign(size_t(pic.width) * size_t(pic.height), 0);
            EachPixel(m, [&](size_t, int x, int y, uint8_t c) { pic.pixels[size_t(y - minY) * size_t(pic.width) + size_t(x - minX)] = c; });
            for (int pass = 0; pass < 2; pass++)
            {
                std::vector<uint8_t> next = pic.pixels;
                for (int y = 0; y < pic.height; y++)
                    for (int x = 0; x < pic.width; x++)
                    {
                        if (pic.pixels[size_t(y) * size_t(pic.width) + size_t(x)]) continue;
                        static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
                        for (int n = 0; n < 4; n++)
                        {
                            const int xx = x + dx[n], yy = y + dy[n];
                            if (xx < 0 || yy < 0 || xx >= pic.width || yy >= pic.height) continue;
                            if (const uint8_t c = pic.pixels[size_t(yy) * size_t(pic.width) + size_t(xx)]) { next[size_t(y) * size_t(pic.width) + size_t(x)] = c; break; }
                        }
                    }
                pic.pixels.swap(next);
            }
            return true;
        }
    }

    IobMesh BuildIobMesh(const IobModel& m, int halfWidth, int offsetY, bool centre)
    {
        IobMesh out;
        std::vector<Box> boxes;
        int minX = 0, minY = 0;
        if (!MakePicture(m, out.picture, boxes, minX, minY)) return out;

        // the patches that are triangles of known points
        std::vector<size_t> use;
        for (size_t i = 0; i < m.patches.size(); i++)
        {
            const auto& n = m.patches[i].normals;
            if (!boxes[i].Empty() && n[0] < m.points.size() && n[1] < m.points.size() && n[2] < m.points.size()) use.push_back(i);
        }
        if (use.size() < 3) return out;
        auto point = [&](size_t i, int k) { const auto& p = m.points[m.patches[i].normals[k]]; return std::array<double, 3>{ double(p[0]), double(p[1]), double(p[2]) }; };

        // the affine map, first from each triangle's middle to its box's, then each box edge from the corner that
        // reaches it, a few times over
        double M[2][4] = {};
        for (int r = 0; r < 2; r++)
        {
            Solver4 s;
            for (size_t i : use)
            {
                double row[4] = { 0, 0, 0, 1 };
                for (int k = 0; k < 3; k++) { const auto p = point(i, k); for (int j = 0; j < 3; j++) row[j] += p[size_t(j)] / 3.0; }
                const Box& b = boxes[i];
                s.Add(row, r == 0 ? (b.x0 + b.x1 + 1) * 0.5 : (b.y0 + b.y1 + 1) * 0.5);
            }
            if (!s.Solve(M[r])) return out;
        }
        auto project = [&](int r, const std::array<double, 3>& p) { return M[r][0] * p[0] + M[r][1] * p[1] + M[r][2] * p[2] + M[r][3]; };
        double sum = 0;
        int count = 0;
        for (int pass = 0; pass < 12; pass++)
        {
            sum = 0;
            count = 0;
            double next[2][4];
            for (int r = 0; r < 2; r++)
            {
                Solver4 s;
                for (size_t i : use)
                {
                    int lo = 0, hi = 0;
                    double vlo = 1e300, vhi = -1e300;
                    for (int k = 0; k < 3; k++)
                    {
                        const double v = project(r, point(i, k));
                        if (v < vlo) { vlo = v; lo = k; }
                        if (v > vhi) { vhi = v; hi = k; }
                    }
                    const Box& b = boxes[i];
                    const double want0 = r == 0 ? b.x0 : b.y0, want1 = (r == 0 ? b.x1 : b.y1) + 1;
                    sum += (vlo - want0) * (vlo - want0) + (vhi - want1) * (vhi - want1);
                    count += 2;
                    const auto pl = point(i, lo), ph = point(i, hi);
                    const double rl[4] = { pl[0], pl[1], pl[2], 1 }, rh[4] = { ph[0], ph[1], ph[2], 1 };
                    s.Add(rl, want0);
                    s.Add(rh, want1);
                }
                if (!s.Solve(next[r])) return out;
            }
            std::copy(&next[0][0], &next[0][0] + 8, &M[0][0]);
        }
        out.rms = count ? std::sqrt(sum / count) : 0;

        // the map's turning part as the game's view of a turned and scaled model: L = G (s R), G's rows (1, 0, 0)
        // and (0, a, -b); with g = |(0, a, -b)| the rows of L / (1, g) are s times two orthonormal rows (the nearest
        // such: (L' L'^T)^-1/2 L')
        const double a = ProjA, b = ProjB, g = std::sqrt(a * a + b * b);
        double l1[3] = { M[0][0], M[0][1], M[0][2] }, l2[3] = { M[1][0] / g, M[1][1] / g, M[1][2] / g };
        const double p11 = l1[0] * l1[0] + l1[1] * l1[1] + l1[2] * l1[2], p22 = l2[0] * l2[0] + l2[1] * l2[1] + l2[2] * l2[2];
        const double p12 = l1[0] * l2[0] + l1[1] * l2[1] + l1[2] * l2[2];
        const double det = p11 * p22 - p12 * p12;
        if (!(det > 1e-12)) return out;
        const double sd = std::sqrt(det), st = std::sqrt(p11 + p22 + 2 * sd);
        // S = sqrt(P) = (P + sd I) / st; its inverse
        const double s11 = (p11 + sd) / st, s22 = (p22 + sd) / st, s12 = p12 / st;
        const double sdet = s11 * s22 - s12 * s12;
        const double i11 = s22 / sdet, i22 = s11 / sdet, i12 = -s12 / sdet;
        double n1[3], n2[3];
        for (int j = 0; j < 3; j++) { n1[j] = i11 * l1[j] + i12 * l2[j]; n2[j] = i12 * l1[j] + i22 * l2[j]; }
        const double scale = (s11 + s22) * 0.5;
        double n3[3];
        Cross(n1, n2, n3);
        // the view's own axes: q1 across, q2 up the picture, q3 along the view
        const double q[3][3] = { { 1, 0, 0 }, { 0, a / g, -b / g }, { 0, b / g, a / g } };
        double best[3][3] = {};
        double upright = -1;
        for (int sign = -1; sign <= 1; sign += 2)
        {
            const double rows[3][3] = { { n1[0], n1[1], n1[2] }, { n2[0], n2[1], n2[2] }, { sign * n3[0], sign * n3[1], sign * n3[2] } };
            double A[3][3];
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) A[i][j] = scale * (q[0][i] * rows[0][j] + q[1][i] * rows[1][j] + q[2][i] * rows[2][j]);
            // the model's y (its height) as near up or down as it can be
            const double len = std::sqrt(A[0][1] * A[0][1] + A[1][1] * A[1][1] + A[2][1] * A[2][1]);
            const double v = len > 0 ? std::abs(A[2][1]) / len : 0;
            if (v > upright) { upright = v; std::copy(&A[0][0], &A[0][0] + 9, &best[0][0]); }
        }
        // made to project exactly as the fit does (the depth as the turned model has it): A += G+ (L - G A)
        const double gp[3][2] = { { 1, 0 }, { 0, a / (g * g) }, { 0, -b / (g * g) } };
        double GA[2][3];
        for (int j = 0; j < 3; j++) { GA[0][j] = best[0][j]; GA[1][j] = a * best[1][j] - b * best[2][j]; }
        double A[3][3];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) A[i][j] = best[i][j] + gp[i][0] * (M[0][j] - GA[0][j]) + gp[i][1] * (M[1][j] - GA[1][j]);
        {
            // the model's up (-y, the model's height up negative) as the fit has it
            const double ux = -A[0][1], uy = -A[1][1], uz = -A[2][1], ul = std::sqrt(ux * ux + uy * uy + uz * uz);
            if (ul > 1e-9) { const double sgn = uz < 0 ? -1.0 : 1.0; out.up[0] = sgn * ux / ul; out.up[1] = sgn * uy / ul; out.up[2] = sgn * uz / ul; }
        }
        const double d[3] = { 0, b / g, a / g };       // along the view: the picture doesn't change
        // the offset: the fit's constant, and the patches' own place from the object's screen point (-halfWidth,
        // offsetY), along the view so the lowest point stands on the ground (height 0)
        const double cx = M[0][3] - halfWidth, cy = M[1][3] + offsetY;
        double t[3] = { gp[0][0] * cx, gp[1][1] * cy, gp[2][1] * cy };
        double lowest = 1e300;
        for (const auto& p : m.points)
            lowest = std::min(lowest, A[2][0] * p[0] + A[2][1] * p[1] + A[2][2] * p[2] + t[2]);
        const double k = -lowest / d[2];
        for (int j = 0; j < 3; j++) t[j] += k * d[j];
        // (the owner: buildings "still wonky") the level mesh. The pictures aren't a rigid model under the game's
        // view (a building's picture is often half as tall as its width makes it), so a rigid fit leans the model
        // to match. Instead the model's height is held straight up and its plan takes what the picture needs: up
        // (v) is the model's y with what moves the picture's x taken out (going up doesn't move a point across);
        // h1, h2 the model's directions square to it. The picture's x row gives the world's x, its y row, split, the
        // world's y (the part across, / a) and height (the part along v, / -b): the picture is the fit's exactly.
        // Placed as the fit is: its origin's picture point kept, its lowest point on the ground.
        const double r0[3] = { M[0][0], M[0][1], M[0][2] }, r1[3] = { M[1][0], M[1][1], M[1][2] };
        const double r0l = r0[0] * r0[0] + r0[1] * r0[1] + r0[2] * r0[2];
        double v[3] = { 0, 1, 0 }, h1[3] = { 1, 0, 0 }, h2[3] = { 0, 0, 1 };
        if (r0l > 1e-12)
        {
            for (int j = 0; j < 3; j++) v[j] -= r0[1] / r0l * r0[j];
            const double vl = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (vl > 1e-9)
            {
                for (double& c : v) c /= vl;
                const double rl = std::sqrt(r0l);
                for (int j = 0; j < 3; j++) h1[j] = r0[j] / rl;
                Cross(v, h1, h2);
                out.level = true;
                out.levelFit = std::abs(r0[1]) / rl;      // how far the model's y moves the picture across
            }
        }
        auto dot = [](const double* x, const double* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
        // (the owner: "the civillian factories have the main building out of alignment - they should be in the middle
        // of the 4 tall pipe[s]") the model's up as it's kept is a little tipped toward its depth (the rigid fits'
        // lean about x, the same in most models), which put the plan behind the object's point: the cotton mill 35
        // units north of its chimneys' middle, where its point is. The picture can't tell up from depth along the
        // view, so up is turned about the model's across (h1) to the turn, within 30 degrees, that centres the plan
        // on the object's point (the box's rule, and the game's: an object stands round its point); still upright,
        // the picture still the same
        const double v0[3] = { v[0], v[1], v[2] }, h20[3] = { h2[0], h2[1], h2[2] };
        auto planCentre = [&](double th, double& centre) {
            const double c = std::cos(th), s = std::sin(th);
            double vt[3], ht[3];
            for (int j = 0; j < 3; j++) { vt[j] = c * v0[j] + s * h20[j]; ht[j] = c * h20[j] - s * v0[j]; }
            const double ky = dot(r1, ht) / a, kzt = -dot(r1, vt) / b, ky1 = dot(r1, h1) / a;
            double top = -1e300;
            for (const auto& p : m.points) { const double pp[3] = { double(p[0]), double(p[1]), double(p[2]) }; top = std::max(top, -kzt * dot(vt, pp)); }
            const double ty = (cy + b * top) / a;
            double lo = 1e300, hi = -1e300;
            for (size_t i : use)
                for (int k = 0; k < 3; k++)
                {
                    const auto p = point(i, k);
                    const double pp[3] = { p[0], p[1], p[2] };
                    const double y = ky1 * dot(h1, pp) + ky * dot(ht, pp) + ty;
                    lo = std::min(lo, y); hi = std::max(hi, y);
                }
            centre = (lo + hi) * 0.5;
            return hi > lo;
        };
        // Not a piece of a bigger building (the Martian base's parts, the power plant's ends: their point is the whole
        // one's middle, not theirs): one whose picture isn't round its point across (the across is the picture's own,
        // whatever up is), or that no turn within 25 degrees centres, is left as it is
        bool centred = false;
        {
            double xlo = 1e300, xhi = -1e300;
            for (size_t i : use)
                for (int k = 0; k < 3; k++) { const auto p = point(i, k); const double pp[3] = { p[0], p[1], p[2] }; const double x = dot(r0, pp) + cx; xlo = std::min(xlo, x); xhi = std::max(xhi, x); }
            centred = xhi > xlo && std::abs((xlo + xhi) * 0.5) <= 0.2 * (xhi - xlo);
        }
        if (out.level && centre && centred)
        {
            double bestTh = 0, bestOff = 1e300;
            for (int step = -60; step <= 60; step++)
            {
                const double th = step * 0.5 * 3.14159265358979323846 / 180.0;
                double centre = 0;
                if (planCentre(th, centre) && std::abs(centre) < bestOff) { bestOff = std::abs(centre); bestTh = th; }
            }
            if (std::abs(bestTh) <= 25.0 * 3.14159265358979323846 / 180.0 && bestOff < 4.0)
            {
                const double c = std::cos(bestTh), s = std::sin(bestTh);
                for (int j = 0; j < 3; j++) { v[j] = c * v0[j] + s * h20[j]; h2[j] = c * h20[j] - s * v0[j]; }
                out.levelTurn = bestTh * 180.0 / 3.14159265358979323846;
            }
        }
        const double hx1 = dot(r0, h1), hy1 = dot(r1, h1) / a, hy2 = dot(r1, h2) / a, kz = -dot(r1, v) / b;
        {
            // (diagnostic) where the model's own x and z go in the plan: degrees from east, and their lengths
            const double ex[3] = { 1, 0, 0 }, ez[3] = { 0, 0, 1 };
            const double xx = hx1 * dot(h1, ex), xy = hy1 * dot(h1, ex) + hy2 * dot(h2, ex);
            const double zx = hx1 * dot(h1, ez), zy = hy1 * dot(h1, ez) + hy2 * dot(h2, ez);
            out.planAxes[0] = std::atan2(r1[0] / a, r0[0]) * 180.0 / 3.14159265358979323846; out.planAxes[1] = std::hypot(r0[0], r1[0] / a);
            out.planAxes[2] = std::atan2(r1[2] / a, r0[2]) * 180.0 / 3.14159265358979323846; out.planAxes[3] = std::hypot(r0[2], r1[2] / a);
        }
        double ltz = -1e300;
        for (const auto& p : m.points)
        {
            const double pp[3] = { double(p[0]), double(p[1]), double(p[2]) };
            ltz = std::max(ltz, -kz * dot(v, pp));
        }
        const double ltx = cx, lty = (cy + b * ltz) / a;
        for (size_t i : use)
        {
            IobMesh::Face f;
            f.patch = int(i);
            for (int c = 0; c < 3; c++)
            {
                const auto p = point(i, c);
                IobMesh::Corner& o = f.c[size_t(c)];
                o.x = A[0][0] * p[0] + A[0][1] * p[1] + A[0][2] * p[2] + t[0];
                o.y = A[1][0] * p[0] + A[1][1] * p[1] + A[1][2] * p[2] + t[1];
                o.z = A[2][0] * p[0] + A[2][1] * p[1] + A[2][2] * p[2] + t[2];
                o.u = project(0, p) - minX;
                o.v = project(1, p) - minY;
                const double pp[3] = { p[0], p[1], p[2] };
                const double ph1 = dot(h1, pp), ph2 = dot(h2, pp), pv = dot(v, pp);
                o.lx = hx1 * ph1 + ltx;
                o.ly = hy1 * ph1 + hy2 * ph2 + lty;
                o.lz = kz * pv + ltz;
            }
            out.faces.push_back(f);
        }
        out.scale = scale;
        out.ok = std::isfinite(out.rms) && out.rms <= 6.0 && scale > 0;
        return out;
    }
}

namespace wow
{
    std::vector<int> IobPictureOwners(const IobModel& m, const IobMesh& mesh, int* originX, int* originY)
    {
        int minX = 0, minY = 0;
        EachPixel(m, [&](size_t, int x, int y, uint8_t) { minX = std::min(minX, x); minY = std::min(minY, y); });
        if (originX) *originX = minX;
        if (originY) *originY = minY;
        const int w = mesh.picture.width, h = mesh.picture.height;
        std::vector<int> owner(size_t(std::max(0, w)) * size_t(std::max(0, h)), -1);
        EachPixel(m, [&](size_t i, int x, int y, uint8_t) {
            const int px = x - minX, py = y - minY;
            if (px >= 0 && py >= 0 && px < w && py < h) owner[size_t(py) * size_t(w) + size_t(px)] = int(i);
        });
        return owner;
    }

    IobMesh BoxIobMesh(const IobModel& m, int halfWidth, int offsetY)
    {
        IobMesh out;
        std::vector<Box> boxes;
        int minX = 0, minY = 0;
        if (!MakePicture(m, out.picture, boxes, minX, minY)) return out;
        Box all;
        for (const Box& b : boxes)
            if (!b.Empty()) { all.x0 = std::min(all.x0, b.x0); all.y0 = std::min(all.y0, b.y0); all.x1 = std::max(all.x1, b.x1); all.y1 = std::max(all.y1, b.y1); }
        if (all.Empty()) return out;
        const double a = ProjA, b = ProjB;
        // the picture's patch point (px, py) of a world offset (x east, y south, z up) from the ground point under
        // the object's screen point: px = x + halfWidth, py = a y - b z - offsetY (as BuildIobMesh places a fit)
        const double x0 = all.x0 - halfWidth, x1 = all.x1 + 1 - halfWidth;
        const double top = all.y0, bottom = all.y1 + 1, tall = bottom - top;
        // its front's foot at the picture's bottom; its depth twice the front's distance from the ground point
        // (the screen point the middle of its plan), the rest of the picture its height; a depth taking more than
        // 70% of the picture, or none, is half of it
        const double y1 = (bottom + offsetY) / a;
        double depth = 2.0 * y1, height = (tall - a * depth) / b;
        if (!(depth > 0) || height < 0.3 * tall / b) { depth = 0.5 * tall / a; height = 0.5 * tall / b; }
        const double y0 = y1 - depth, width = x1 - x0;
        auto u = [&](double x) { return x + halfWidth - minX; };
        auto v = [&](double y, double z) { return a * y - b * z - offsetY - minY; };
        // a quad of four corners (x, y, z, picture u, v), made two faces wound to face out (n): the replacement
        // models' winding (-(b - a) x (c - a) along the outward normal)
        auto quad = [&](const double c[4][5], const double n[3]) {
            for (int t = 0; t < 2; t++)
            {
                IobMesh::Face f;
                f.patch = -1;
                const int idx[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
                for (int k = 0; k < 3; k++)
                {
                    const double* s = c[idx[t][k]];
                    f.c[size_t(k)].x = s[0]; f.c[size_t(k)].y = s[1]; f.c[size_t(k)].z = s[2]; f.c[size_t(k)].u = s[3]; f.c[size_t(k)].v = s[4];
                }
                const auto &p = f.c[0], &q = f.c[1], &r = f.c[2];
                const double e1[3] = { q.x - p.x, q.y - p.y, q.z - p.z }, e2[3] = { r.x - p.x, r.y - p.y, r.z - p.z };
                double cr[3];
                Cross(e1, e2, cr);
                if (-(cr[0] * n[0] + cr[1] * n[1] + cr[2] * n[2]) < 0) std::swap(f.c[1], f.c[2]);
                out.faces.push_back(f);
            }
        };
        const double h = height;
        const double side = std::min(depth, width);         // how much of the front a side takes
        {   // the roof
            const double c[4][5] = { { x0, y0, h, u(x0), v(y0, h) }, { x1, y0, h, u(x1), v(y0, h) },
                                     { x1, y1, h, u(x1), v(y1, h) }, { x0, y1, h, u(x0), v(y1, h) } };
            const double n[3] = { 0, 0, 1 };
            quad(c, n);
        }
        {   // the front (south, toward the game's view)
            const double c[4][5] = { { x0, y1, 0, u(x0), v(y1, 0) }, { x1, y1, 0, u(x1), v(y1, 0) },
                                     { x1, y1, h, u(x1), v(y1, h) }, { x0, y1, h, u(x0), v(y1, h) } };
            const double n[3] = { 0, 1, 0 };
            quad(c, n);
        }
        {   // the back: the front's walls
            const double c[4][5] = { { x0, y0, 0, u(x0), v(y1, 0) }, { x1, y0, 0, u(x1), v(y1, 0) },
                                     { x1, y0, h, u(x1), v(y1, h) }, { x0, y0, h, u(x0), v(y1, h) } };
            const double n[3] = { 0, -1, 0 };
            quad(c, n);
        }
        {   // the west side: the front's left end, round the corner
            const double c[4][5] = { { x0, y1, 0, u(x0), v(y1, 0) }, { x0, y0, 0, u(x0 + side), v(y1, 0) },
                                     { x0, y0, h, u(x0 + side), v(y1, h) }, { x0, y1, h, u(x0), v(y1, h) } };
            const double n[3] = { -1, 0, 0 };
            quad(c, n);
        }
        {   // the east side: the front's right end
            const double c[4][5] = { { x1, y1, 0, u(x1), v(y1, 0) }, { x1, y0, 0, u(x1 - side), v(y1, 0) },
                                     { x1, y0, h, u(x1 - side), v(y1, h) }, { x1, y1, h, u(x1), v(y1, h) } };
            const double n[3] = { 1, 0, 0 };
            quad(c, n);
        }
        out.ok = true;
        out.box = true;
        out.scale = 1;
        return out;
    }

    bool ExportIobObj(const IobModel& m, const IobMesh& mesh, const std::string& mtlName, const std::string& texture,
                      std::string& obj, std::string& mtl)
    {
        if (!mesh.ok || mesh.faces.empty() || mesh.picture.width <= 0 || mesh.picture.height <= 0) return false;
        // one OBJ point (and texture place) for each of the model's points a face uses, in the faces' order
        std::vector<int> index(m.points.size(), 0);
        std::string v, vt, f;
        int next = 1;
        char line[160];
        for (const IobMesh::Face& face : mesh.faces)
        {
            int at[3];
            for (int k = 0; k < 3; k++)
            {
                const size_t p = m.patches[size_t(face.patch)].normals[k];
                if (!index[p])
                {
                    const IobMesh::Corner& c = face.c[size_t(k)];
                    std::snprintf(line, sizeof line, "v %.4f %.4f %.4f\n", c.x, c.z, c.y);
                    v += line;
                    std::snprintf(line, sizeof line, "vt %.6f %.6f\n", c.u / mesh.picture.width, 1.0 - c.v / mesh.picture.height);
                    vt += line;
                    index[p] = next++;
                }
                at[k] = index[p];
            }
            std::snprintf(line, sizeof line, "f %d/%d %d/%d %d/%d\n", at[0], at[0], at[1], at[1], at[2], at[2]);
            f += line;
        }
        obj = "# WoWEngine: a building (IOB) as a mesh, world units from its ground point, y up (docs/MODELS.md)\n";
        obj += "mtllib " + mtlName + "\no building\n" + v + vt + "usemtl picture\n" + f;
        mtl = "newmtl picture\n" + (texture.empty() ? std::string("Kd 1 1 1\n") : "map_Kd " + texture + "\n");
        return true;
    }

    IobMesh IobMeshFromPieces(const IobModel& m, const std::vector<MeshPiece>& pieces, std::vector<std::string>& warnings)
    {
        IobMesh out;
        std::vector<Box> boxes;
        int minX = 0, minY = 0;
        if (!MakePicture(m, out.picture, boxes, minX, minY)) { warnings.push_back("the IOB has no picture"); return out; }
        int noUv = 0;
        for (const MeshPiece& piece : pieces)
            for (const MeshPiece::Triangle& t : piece.triangles)
            {
                IobMesh::Face face;
                face.patch = -1;
                bool good = true;
                for (int k = 0; k < 3; k++)
                {
                    if (t.point[k] < 0 || size_t(t.point[k]) >= piece.points.size()) { good = false; break; }
                    const auto& p = piece.points[size_t(t.point[k])];
                    IobMesh::Corner& c = face.c[size_t(k)];
                    c.x = p[0]; c.y = p[2]; c.z = p[1];
                    c.u = double(t.uv[k][0]) * out.picture.width;
                    c.v = (1.0 - double(t.uv[k][1])) * out.picture.height;
                }
                if (!good) continue;
                if (!t.hasUv) noUv++;
                out.faces.push_back(face);
            }
        if (noUv) warnings.push_back(std::to_string(noUv) + " triangles without texture places (drawn from the picture's corner)");
        if (out.faces.empty()) { warnings.push_back("no triangles"); return out; }
        out.ok = true;
        out.scale = 1;
        return out;
    }

}
