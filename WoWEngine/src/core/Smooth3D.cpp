#include "core/Smooth3D.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <utility>

namespace wow::smooth3d
{
    namespace
    {
        Point Sub(const Point& a, const Point& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
        double Dot(const Point& a, const Point& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
        Point Cross(const Point& a, const Point& b) { return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] }; }
        bool Unit(Point& v)
        {
            const double len = std::sqrt(Dot(v, v));
            if (len < 1e-9) return false;
            for (double& k : v) k /= len;
            return true;
        }

        // two faces in one plane (near enough) whose insides overlap: a marking over a hull
        bool Over(const Triangle& a, const Point& na, const Triangle& b, const Point& nb)
        {
            constexpr double Near = 3.0, Deep = 0.25;       // world units
            if (std::abs(Dot(na, nb)) < 0.995) return false;
            for (const Point& p : b) if (std::abs(Dot(na, Sub(p, a[0]))) > Near) return false;
            for (const Triangle* t : { &a, &b })
                for (int i = 0; i < 3; i++)
                {
                    Point axis = Cross(na, Sub((*t)[size_t(i + 1) % 3], (*t)[size_t(i)]));
                    if (!Unit(axis)) continue;
                    double a0 = 1e300, a1 = -1e300, b0 = 1e300, b1 = -1e300;
                    for (int k = 0; k < 3; k++)
                    {
                        const double p = Dot(axis, a[size_t(k)]), q = Dot(axis, b[size_t(k)]);
                        a0 = std::min(a0, p); a1 = std::max(a1, p); b0 = std::min(b0, q); b1 = std::max(b1, q);
                    }
                    if (std::min(a1, b1) - std::max(a0, b0) <= Deep) return false;
                }
            return true;
        }
    }

    Point Patch::At(double a, double b, double c) const
    {
        Point p{};
        for (size_t k = 0; k < 3; k++)
            p[k] = corner[0][k] * a * a * a + corner[1][k] * b * b * b + corner[2][k] * c * c * c
                 + 3 * (edge[0][0][k] * a * a * b + edge[0][1][k] * a * b * b
                      + edge[1][0][k] * b * b * c + edge[1][1][k] * b * c * c
                      + edge[2][0][k] * c * c * a + edge[2][1][k] * c * a * a)
                 + 6 * middle[k] * a * b * c;
        return p;
    }

    bool Build(std::span<const Triangle> tris, std::vector<Patch>& out, double creaseDegrees)
    {
        const size_t n = tris.size();
        out.assign(n, {});

        // the corners at one place made one vertex
        std::map<std::array<int64_t, 3>, int> places;
        std::vector<std::array<int, 3>> vert(n);
        std::vector<Point> normal(n);
        std::vector<uint8_t> solid(n, 0);       // has an area
        for (size_t f = 0; f < n; f++)
        {
            for (size_t i = 0; i < 3; i++)
            {
                const Point& p = tris[f][i];
                const std::array<int64_t, 3> key{ std::llround(p[0] * 8), std::llround(p[1] * 8), std::llround(p[2] * 8) };
                vert[f][i] = places.emplace(key, int(places.size())).first->second;
            }
            normal[f] = Cross(Sub(tris[f][1], tris[f][0]), Sub(tris[f][2], tris[f][0]));
            solid[f] = Unit(normal[f]) && vert[f][0] != vert[f][1] && vert[f][1] != vert[f][2] && vert[f][2] != vert[f][0];
        }

        std::vector<uint8_t> flat(n, 0);        // lies over another face: kept as it is
        for (size_t f = 0; f < n; f++)
            for (size_t g = f + 1; g < n; g++)
                if (solid[f] && solid[g] && Over(tris[f], normal[f], tris[g], normal[g])) flat[f] = flat[g] = 1;

        std::map<std::pair<int, int>, std::vector<std::pair<int, int>>> edges;       // (vertices) -> (face, its edge)
        for (size_t f = 0; f < n; f++)
            if (solid[f])
                for (int i = 0; i < 3; i++)
                {
                    const int a = vert[f][size_t(i)], b = vert[f][size_t(i + 1) % 3];
                    edges[{ std::min(a, b), std::max(a, b) }].push_back({ int(f), i });
                }

        // the corners joined across the gentle edges (union-find, each with which way its normal faces against its
        // root's: the models' winding isn't kept the same way round)
        std::vector<int> parent(n * 3), sign(n * 3, 1);
        for (size_t i = 0; i < parent.size(); i++) parent[i] = int(i);
        auto find = [&](int x) {
            int s = 1;
            while (parent[size_t(x)] != x) { s *= sign[size_t(x)]; x = parent[size_t(x)]; }
            return std::pair<int, int>{ x, s };
        };
        std::vector<std::array<uint8_t, 3>> gentle(n, { 0, 0, 0 });
        const double limit = std::cos((creaseDegrees + 0.01) * 3.14159265358979323846 / 180.0);
        for (const auto& [key, users] : edges)
        {
            if (users.size() != 2) continue;
            const auto [f, i] = users[0];
            const auto [g, j] = users[1];
            if (flat[size_t(f)] || flat[size_t(g)]) continue;
            // the bend from where each face's third corner is beside the edge, whichever way round they're wound
            const Point& p = tris[size_t(f)][size_t(i)];
            Point e = Sub(tris[size_t(f)][size_t(i + 1) % 3], p);
            if (!Unit(e)) continue;
            auto beside = [&](int face, int at) {
                Point d = Sub(tris[size_t(face)][size_t(at + 2) % 3], p);
                const double along = Dot(d, e);
                for (size_t k = 0; k < 3; k++) d[k] -= e[k] * along;
                Unit(d);
                return d;
            };
            const Point d1 = beside(f, i), d2 = beside(g, j);
            if (-Dot(d1, d2) < limit) continue;
            // g's normal the way f's goes on over the edge
            const Point over = Cross(e, d2);
            const int turn = -Dot(over, normal[size_t(g)]) * Dot(Cross(e, d1), normal[size_t(f)]) >= 0 ? 1 : -1;
            gentle[size_t(f)][size_t(i)] = gentle[size_t(g)][size_t(j)] = 1;
            for (int end = 0; end < 2; end++)
            {
                const int cf = (i + end) % 3;
                const int cg = vert[size_t(g)][size_t(j)] == vert[size_t(f)][size_t(cf)] ? j : (j + 1) % 3;
                const auto [ra, sa] = find(f * 3 + cf);
                const auto [rb, sb] = find(g * 3 + cg);
                if (ra == rb) continue;
                parent[size_t(rb)] = ra;
                sign[size_t(rb)] = sa * sb * turn;
            }
        }

        // each group's normal, its faces' weighted by their angles at the vertex
        std::vector<Point> sum(n * 3, Point{});
        for (size_t f = 0; f < n; f++)
            if (solid[f])
                for (size_t i = 0; i < 3; i++)
                {
                    Point a = Sub(tris[f][(i + 1) % 3], tris[f][i]), b = Sub(tris[f][(i + 2) % 3], tris[f][i]);
                    Unit(a); Unit(b);
                    const double angle = std::acos(std::clamp(Dot(a, b), -1.0, 1.0));
                    const auto [r, s] = find(int(f * 3 + i));
                    for (size_t k = 0; k < 3; k++) sum[size_t(r)][k] += normal[f][k] * angle * s;
                }

        // the outlines (the creases and the open edges): at a vertex where just two of them meet and go on within the
        // crease angle they're one curve, so a round rim or wheel rounds too; else a corner, which stays
        auto other = [&](int f, int i) { return vert[size_t(f)][size_t(i + 1) % 3]; };
        std::vector<uint8_t> straight(n * 3, 0);        // an edge of a face lying over another
        std::map<int, std::vector<std::pair<int, Point>>> outline;      // vertex -> (the other end, the way to it)
        for (const auto& [key, users] : edges)
        {
            const auto [f, i] = users[0];
            if (std::any_of(users.begin(), users.end(), [&](const std::pair<int, int>& u) { return flat[size_t(u.first)] != 0; }))
            {
                for (const auto& [g, j] : users) straight[size_t(g * 3 + j)] = 1;
                continue;
            }
            if (gentle[size_t(f)][size_t(i)]) continue;
            Point d = Sub(tris[size_t(f)][size_t(i + 1) % 3], tris[size_t(f)][size_t(i)]);
            if (!Unit(d)) continue;
            const int from = vert[size_t(f)][size_t(i)], to = other(f, i);
            outline[from].push_back({ to, d });
            outline[to].push_back({ from, { -d[0], -d[1], -d[2] } });
        }
        // the control point beside corner `from` of an outline edge to `to`
        auto along = [&](int from, int to, const Point& p, const Point& q) {
            Point c{ (2 * p[0] + q[0]) / 3, (2 * p[1] + q[1]) / 3, (2 * p[2] + q[2]) / 3 };
            const auto at = outline.find(from);
            if (at == outline.end() || at->second.size() != 2) return c;
            const auto& [a, da] = at->second[0];
            const auto& [b, db] = at->second[1];
            if (a != to && b != to) return c;
            const Point& mine = a == to ? da : db;
            const Point& on = a == to ? db : da;
            if (-Dot(mine, on) < limit) return c;
            Point t = Sub(mine, on);
            if (!Unit(t)) return c;
            const Point d = Sub(q, p);
            const double len = std::sqrt(Dot(d, d));
            for (size_t k = 0; k < 3; k++) c[k] = p[k] + t[k] * len / 3;
            return c;
        };

        bool any = false;
        for (size_t f = 0; f < n; f++)
        {
            Patch& patch = out[f];
            patch.corner = tris[f];
            std::array<Point, 3> at{};
            for (size_t i = 0; i < 3; i++)
            {
                at[i] = sum[size_t(find(int(f * 3 + i)).first)];
                if (!Unit(at[i])) at[i] = normal[f];
            }
            for (size_t i = 0; i < 3; i++)
            {
                const size_t j = (i + 1) % 3;
                const Point& p = tris[f][i];
                const Point& q = tris[f][j];
                // (the normals' signs don't matter here: each comes twice)
                const double wp = gentle[f][i] ? Dot(Sub(q, p), at[i]) : 0.0;
                const double wq = gentle[f][i] ? Dot(Sub(p, q), at[j]) : 0.0;
                for (size_t k = 0; k < 3; k++)
                {
                    patch.edge[i][0][k] = (2 * p[k] + q[k] - wp * at[i][k]) / 3;
                    patch.edge[i][1][k] = (2 * q[k] + p[k] - wq * at[j][k]) / 3;
                }
                if (solid[f] && !gentle[f][i] && !straight[f * 3 + i])
                {
                    patch.edge[i][0] = along(vert[f][i], vert[f][j], p, q);
                    patch.edge[i][1] = along(vert[f][j], vert[f][i], q, p);
                }
                for (size_t k = 0; k < 3; k++)
                    if (std::abs(patch.edge[i][0][k] - (2 * p[k] + q[k]) / 3) > 0.05 || std::abs(patch.edge[i][1][k] - (2 * q[k] + p[k]) / 3) > 0.05)
                        patch.curved = true;
            }
            for (size_t k = 0; k < 3; k++)
            {
                double e = 0, v = 0;
                for (size_t i = 0; i < 3; i++) { e += patch.edge[i][0][k] + patch.edge[i][1][k]; v += tris[f][i][k]; }
                e /= 6; v /= 3;
                patch.middle[k] = e + (e - v) / 2;
            }
            any |= patch.curved;
        }
        return any;
    }

    bool BuildKept(std::span<const Triangle> tris, std::vector<Patch>& out, double creaseDegrees)
    {
        // a frame that goes with the shape: its first triangle with an area
        Point from{}, x{}, y{}, z{};
        bool framed = false;
        for (const Triangle& t : tris)
        {
            x = Sub(t[1], t[0]);
            z = Cross(x, Sub(t[2], t[0]));
            if (!Unit(x) || !Unit(z)) continue;
            y = Cross(z, x);
            from = t[0];
            framed = true;
            break;
        }
        if (!framed) return Build(tris, out, creaseDegrees);

        uint64_t key = 1469598103934665603ull;
        auto mix = [&](int64_t v) { key = (key ^ uint64_t(v)) * 1099511628211ull; };
        mix(int64_t(tris.size()));
        mix(std::llround(creaseDegrees * 16));
        for (const Triangle& t : tris)
            for (const Point& p : t)
            {
                const Point d = Sub(p, from);
                // (to a quarter of a world unit, off the halves and wholes the models' points sit on)
                mix(std::llround(Dot(d, x) * 4 + 0.137));
                mix(std::llround(Dot(d, y) * 4 + 0.137));
                mix(std::llround(Dot(d, z) * 4 + 0.137));
            }

        struct Kept { std::vector<Patch> patches; bool any = false; };     // (in the shape's frame)
        static std::unordered_map<uint64_t, Kept> kept;
        static size_t held = 0;
        // every point of a patch moved by the same rule
        auto moved = [](Patch p, auto&& move) {
            for (Point& q : p.corner) q = move(q);
            for (auto& e : p.edge) for (Point& q : e) q = move(q);
            p.middle = move(p.middle);
            return p;
        };
        if (const auto at = kept.find(key); at != kept.end())
        {
            out.resize(tris.size());
            const auto place = [&](const Point& q) {
                Point p;
                for (size_t k = 0; k < 3; k++) p[k] = from[k] + q[0] * x[k] + q[1] * y[k] + q[2] * z[k];
                return p;
            };
            for (size_t f = 0; f < tris.size(); f++)
            {
                out[f] = moved(at->second.patches[f], place);
                out[f].corner = tris[f];      // (exactly where they are)
            }
            return at->second.any;
        }

        const bool any = Build(tris, out, creaseDegrees);
        if (held > 200000) { kept.clear(); held = 0; }      // (patches: some tens of megabytes)
        const auto into = [&](const Point& q) {
            const Point d = Sub(q, from);
            return Point{ Dot(d, x), Dot(d, y), Dot(d, z) };
        };
        Kept& k = kept[key];
        k.any = any;
        k.patches.reserve(out.size());
        for (const Patch& p : out) k.patches.push_back(moved(p, into));
        held += out.size();
        return any;
    }

    std::vector<Bary> Split(int segments)
    {
        const int n = std::max(1, segments);
        auto at = [n](int i, int j) {       // i towards corner 1, j towards corner 2
            return std::array<double, 3>{ double(n - i - j) / n, double(i) / n, double(j) / n };
        };
        std::vector<Bary> out;
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n - j; i++)
            {
                out.push_back({ at(i, j), at(i + 1, j), at(i, j + 1) });
                if (i + j < n - 1) out.push_back({ at(i + 1, j), at(i + 1, j + 1), at(i, j + 1) });
            }
        return out;
    }
}
