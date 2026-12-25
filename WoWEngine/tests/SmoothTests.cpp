// core/Smooth3D: which edges are rounded, and that nothing moves or cracks that shouldn't.
#include "Test.h"
#include "core/Smooth3D.h"

#include <cmath>
#include <vector>

using namespace wow;
using smooth3d::Patch;
using smooth3d::Point;
using smooth3d::Triangle;

namespace
{
    // an upright prism of `sides` sides, radius 100, height 50, both ends closed with fans; with `turned`, every other
    // triangle wound the other way (the models' winding isn't kept)
    std::vector<Triangle> Prism(int sides, bool turned = false)
    {
        auto at = [sides](int i, double z) {
            const double a = 2 * 3.14159265358979323846 * (i % sides) / sides;
            return Point{ 100 * std::cos(a), 100 * std::sin(a), z };
        };
        std::vector<Triangle> t;
        for (int i = 0; i < sides; i++)
        {
            t.push_back({ at(i, 0), at(i + 1, 0), at(i + 1, 50) });
            t.push_back({ at(i, 0), at(i + 1, 50), at(i, 50) });
            t.push_back({ Point{ 0, 0, 50 }, at(i, 50), at(i + 1, 50) });
            t.push_back({ Point{ 0, 0, 0 }, at(i + 1, 0), at(i, 0) });
        }
        if (turned) for (size_t i = 0; i < t.size(); i += 2) std::swap(t[i][0], t[i][1]);
        return t;
    }

    bool Near(const Point& a, const Point& b) { return std::abs(a[0] - b[0]) < 1e-6 && std::abs(a[1] - b[1]) < 1e-6 && std::abs(a[2] - b[2]) < 1e-6; }
}

TEST("smoothing: a bend of 35.3 degrees or less is rounded, a sharper one isn't")
{
    std::vector<Patch> out;
    CHECK(smooth3d::Build(Prism(24), out));         // (15 degrees a side)
    CHECK(smooth3d::Build(Prism(11), out));         // (32.7)
    CHECK(!smooth3d::Build(Prism(10), out));        // (36)
    CHECK(!smooth3d::Build(Prism(4), out));         // (a box)
}

TEST("smoothing: a wider angle rounds sharper bends, never a right angle")
{
    std::vector<Patch> out;
    CHECK(smooth3d::Build(Prism(8), out, 45));                          // (45 degrees a side)
    CHECK(!smooth3d::Build(Prism(6), out, 45));                         // (60)
    CHECK(smooth3d::Build(Prism(6), out, 60));
    CHECK(smooth3d::Build(Prism(5), out, smooth3d::CreaseMost));        // (72)
    CHECK(!smooth3d::Build(Prism(4), out, smooth3d::CreaseMost));       // (90)
}

TEST("smoothing: corners stay, rims round out, and faces meet along every shared edge")
{
    for (const bool turned : { false, true })
    {
        const std::vector<Triangle> tris = Prism(12, turned);
        std::vector<Patch> out;
        CHECK(smooth3d::Build(tris, out));
        for (size_t f = 0; f < tris.size(); f++)
        {
            CHECK(Near(out[f].At(1, 0, 0), tris[f][0]));
            CHECK(Near(out[f].At(0, 1, 0), tris[f][1]));
            CHECK(Near(out[f].At(0, 0, 1), tris[f][2]));
        }
        // the side's top edge's middle is out on the circle (the flat one is 3.4 inside), still at the top's height
        const Point side = out[1].At(0, 0.5, 0.5);
        CHECK(std::abs(std::hypot(side[0], side[1]) - 100) < 0.5);
        CHECK(std::abs(side[2] - 50) < 1e-6);
        // every edge point of every face is on a neighbour's edge too: no cracks
        std::vector<Point> points;
        for (const Patch& p : out)
            for (double t : { 0.25, 0.75 })
                for (const Point& q : { p.At(1 - t, t, 0), p.At(0, 1 - t, t), p.At(t, 0, 1 - t) }) points.push_back(q);
        for (const Point& a : points)
        {
            int met = 0;
            for (const Point& b : points) met += Near(a, b);
            CHECK(met >= 2);
        }
    }
}

TEST("smoothing: a marking lying over a face keeps them both flat")
{
    std::vector<Triangle> tris = Prism(12);
    std::vector<Patch> out;
    // a small triangle lying on the top: what's under it keeps its straight edges, the far side still rounds
    tris.push_back(Triangle{ Point{ 40, 5, 50.5 }, Point{ 70, 10, 50.5 }, Point{ 50, 20, 50.5 } });
    CHECK(smooth3d::Build(tris, out));
    CHECK(!out.back().curved);
    CHECK(Near(out[2].At(0, 0.5, 0.5), { (tris[2][1][0] + tris[2][2][0]) / 2, (tris[2][1][1] + tris[2][2][1]) / 2, 50 }));
}

TEST("smoothing: a triangle splits into segments squared")
{
    CHECK(smooth3d::Split(1).size() == 1);
    CHECK(smooth3d::Split(2).size() == 4);
    CHECK(smooth3d::Split(3).size() == 9);
}

TEST("smooth3d: a shape kept and moved gives the patches building it there would")
{
    // a six-sided tube's triangles
    std::vector<smooth3d::Triangle> tris;
    for (int i = 0; i < 6; i++)
    {
        const double a = i * 1.0471975511965976, b = (i + 1) * 1.0471975511965976;
        const smooth3d::Point p{ 40 * std::cos(a), 40 * std::sin(a), 0 }, q{ 40 * std::cos(b), 40 * std::sin(b), 0 };
        const smooth3d::Point P{ p[0], p[1], 50 }, Q{ q[0], q[1], 50 };
        tris.push_back({ p, q, Q });
        tris.push_back({ p, Q, P });
    }
    std::vector<smooth3d::Patch> first, again, fresh;
    smooth3d::BuildKept(tris, first, 75);
    for (auto& t : tris)
        for (auto& p : t)
        {
            const double x = p[0], y = p[1], turn = 0.7;
            p = { x * std::cos(turn) - y * std::sin(turn) + 1000, x * std::sin(turn) + y * std::cos(turn) - 300, p[2] + 12 };
        }
    CHECK_EQ(smooth3d::BuildKept(tris, again, 75), smooth3d::Build(tris, fresh, 75));
    REQUIRE(again.size() == fresh.size());
    for (size_t f = 0; f < fresh.size(); f++)
        for (double u : { 0.2, 0.5 })
        {
            const auto a = again[f].At(u, 0.3, 0.7 - u), b = fresh[f].At(u, 0.3, 0.7 - u);
            for (size_t k = 0; k < 3; k++) CHECK(std::abs(a[k] - b[k]) < 0.5);
        }
}

