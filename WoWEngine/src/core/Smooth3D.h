// MODERN ([Modern] "3D smoothing", the owner: "tesselate the objects and units slightly with angles of 35.3 or
// under"): a model's flat triangles split into curved ones (PN triangles). An edge whose two faces bend by the crease
// angle or less is rounded. The other edges (sharper, open, or shared by three or more) make outlines: where just two
// meet and go on within that angle the outline is one curve (a rim, a wheel), else a corner, which stays. The edges of
// faces lying over one another (a marking on a hull) stay straight. No cracks open and the corners never move. No battle, no SDL (tests/SmoothTests.cpp checks it alone).
#pragma once
#include <array>
#include <span>
#include <vector>

namespace wow::smooth3d
{
    // the crease angle: the owner's 35.3 to begin with, and up to just short of a right angle, so a box never rounds
    constexpr double CreaseDegrees = 35.3, CreaseMost = 89.9;

    using Point = std::array<double, 3>;
    using Triangle = std::array<Point, 3>;

    // a triangle's cubic surface: its corners, two control points along each edge (edge i from corner i to the next:
    // edge[i][0] nearer corner i) and the middle's
    struct Patch
    {
        Triangle corner{};
        std::array<std::array<Point, 2>, 3> edge{};
        Point middle{};
        bool curved = false;        // an edge of it leaves the straight line
        Point At(double a, double b, double c) const;       // the point at barycentric (a, b, c) of the corners
    };

    // the object's triangles' patches, one each in the same order; false if none of them is curved
    bool Build(std::span<const Triangle> triangles, std::vector<Patch>& out, double creaseDegrees = CreaseDegrees);

    // Build's result, kept by the shape whatever its place and turn (a unit's between two remakings of the 3D view
    // mostly only moves), so it's worked out once: the same answer, moved to where the triangles are now. The main
    // thread's only.
    bool BuildKept(std::span<const Triangle> tris, std::vector<Patch>& out, double creaseDegrees);

    // a triangle cut into segments x segments, each as three barycentric corners, wound as the whole
    using Bary = std::array<std::array<double, 3>, 3>;
    std::vector<Bary> Split(int segments);
}
