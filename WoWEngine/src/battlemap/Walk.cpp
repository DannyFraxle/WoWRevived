// MODERN (update 326, docs/WALKABOUT.md): walking about the battle map in first person, the battle paused.
//
// The trick: the battle map is 2.5D (an isometric land of height cells, buildings as pre-rendered pictures, vehicles
// as models seen from one angle), so there is no 3D scene to walk through. Instead the game's own renderer draws the
// whole battlefield twice from its usual angle, once with only the ground and once with everything, into pictures
// the size of the map. The ground picture gives each point of the land its colour (its height is the landscape's);
// where the two pictures differ, something stands there: each column of those pixels is stood up at the point of the
// ground it rises from, its pixels stacked by the iso projection's height scale (a screen row is 1 / 0.691 of a
// world unit of height). The first-person view is then drawn as the early 1990s' landscape renderers drew theirs:
// each screen column a ray over the height map, front to back, filling upward from the last row drawn. The objects
// come out as cut-outs facing the way the original camera looked, the trick the sprite games of that time used too.
// Nothing here touches the battle's state: walking is a view of a paused battle.
#include <atomic>
#include "core/FrameTimes.h"
#include "battlemap/BattleMap.h"
#include "core/ScaleFx.h"
#include "core/Smooth3D.h"
#include "core/Station.h"

#include <algorithm>
#include <map>
#include <unordered_map>
#include <array>
#include <set>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include "core/Bmp.h"
#include "core/Raster3D.h"
#include "platform/Gpu3D.h"
#include "core/FileBytes.h"
#include "core/IsoObject.h"
#include "core/TexturePack.h"
#include "core/MenuLayout.h"
#include <fstream>
#include <cctype>
#include "frontend/Canvas.h"

namespace wow
{
    namespace
    {
        // (the owner: "The level showed the previous map") the GPU painter is one for the whole game and keeps a
        // layer while its key stands; the generations counted from 1 in each battle, so a new battle's first key
        // was the last one's and its ground was kept. Every generation is new across battles now.
        uint64_t NextGpuGen() { static std::atomic<uint64_t> n{ 1 }; return ++n; }
        constexpr double Pi = 3.14159265358979323846;
        constexpr float HeightPerRow = 1.0f / 0.691f;     // the iso projection: a screen row is this much height
        // (round 547) the battle's own view's angle, down from level: its projection leaves out (0, 0.6913, 0.7071)
        const double GameTilt = std::atan2(1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, double(0x2C3E63FB) / 4294967296.0 * 4.0) * 180.0 / Pi;
        double Focal(double fov, int w) { return double(w) * 0.5 / std::tan(fov * Pi / 360.0); }
        uint32_t Mix(uint32_t a, uint32_t b, float t)
        {
            auto ch = [&](int s) { return uint32_t(float((a >> s) & 255) * (1 - t) + float((b >> s) & 255) * t) & 255; };
            return 0xFF000000u | ch(16) << 16 | ch(8) << 8 | ch(0);
        }
    }

    void BattleMap::SetWalkCamera(const std::string& line) { walk.camera = line; }

    void BattleMap::WalkToggle(bool orbit)
    {
        if (walk.on)
        {
            // (round 547) in 3D, back by a glide to the battle's own view of what's looked at (WalkUpdate ends it)
            if (setup.walkDrawing >= 1 && !walk.leaving)
            {
                GlideFromHere();
                walk.leaving = true;
                walk.entryX = float(walk.glideFrom.tx);      // (the battle's view to come back to: what's looked at)
                walk.entryY = float(walk.glideFrom.ty);
                return;
            }
            if (walk.leaving) return;
            walk.on = false; walk.fly = false; walk.orbit = false;
            walk.running = walk.watching = false; walk.ride = -1;
            walk.battleview = false;
            walk.boxDown = walk.boxing = false;
            SDL_Log("Walk about: back to the battle");
            return;
        }
        WalkCapture();
        walk.leaving = false;
        walk.running = walk.watching = false; walk.ride = -1;
        walk.effectPics.clear();
        walk.on = true;
        // (V034-PLAN.md 4.3) [Modern] "3D Battleview": the 3D view is the battle's own, running, the fog of war kept
        // (set first: the view from above's limits are the Battleview's, OrbitTiltLo)
        walk.battleview = setup.battle3D && !setup.watch3D;
        walk.orbit = false;
        // the camera: from the line given (WOWENGINE_WALK or SetWalkCamera), else over the middle of the view,
        // looking the way the original camera does (up the map)
        const int cx = scrollX + viewW / 2;
        const int cy = land.ScreenYToWorldY(cx, scrollY + viewH / 2);
        walk.x = float(cx);
        walk.y = float(cy + 300);
        walk.eye = 60;
        walk.angle = 270;
        walk.pitch = 0;
        std::string line = walk.camera.value_or("");
        if (line.empty()) if (const char* e = std::getenv("WOWENGINE_WALK")) line = e;
        if (!line.empty())
        {
            float v[6] = { walk.x, walk.y, walk.eye, walk.angle, walk.pitch, 0 };
            std::sscanf(line.c_str(), "%f,%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]);
            walk.x = v[0]; walk.y = v[1]; walk.eye = v[2]; walk.angle = v[3]; walk.pitch = v[4]; walk.fly = v[5] != 0;
        }
        // (round 547) in 3D, in by a glide from the battle's own view round its middle
        // (the owner: "the initial map position and angle should be identical to the 2d view - it seems to shift") the
        // 3D Battleview opens at once on the battle's own view (the same point, angle and size: from above, round the
        // view's middle), with no glide in from it
        if (setup.walkDrawing >= 1 && line.empty() && !(setup.battle3D && !setup.watch3D && orbit))
        {
            walk.glideFromOriginal = true;
            walk.entryX = float(cx);
            walk.entryY = float(cy);
            walk.glideLeft = walk.glideTotal = Walk::GlideUpdates;
        }
        SDL_Log("Walk about: at %.0f,%.0f, eye %.0f, facing %.0f (arrows or W/S to walk and turn, A/D to step aside, "
                "Page Up/Down to rise, +/- to look, O to fly, V to look down from above, F8 or Escape to go back)", double(walk.x), double(walk.y),
                double(walk.eye), double(walk.angle));
        if (orbit)
        {
            // (round 544) from above: round the middle of the view, the original's way and angle
            walk.orbit = true;
            walk.fx = float(cx);
            walk.fy = float(cy);
            // (round 547) the battle's own angle, things their size in it
            walk.dist = float(OriginalDist());
            walk.tilt = float(GameTilt);
            walk.angle = 270;
            walk.fzOff = 0;
            if (!line.empty()) { walk.fx = walk.x; walk.fy = walk.y; }
            // (for renders and checks) WOWENGINE_ORBIT="x,y,dist,tilt,angle": the view from above round (x, y), dist
            // along the ground, tilted (degrees down), turned (degrees, 270 up the map); a value left out kept
            if (const char* e = std::getenv("WOWENGINE_ORBIT"))
            {
                float v[5] = { walk.fx, walk.fy, walk.dist, walk.tilt, walk.angle };
                std::sscanf(e, "%f,%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3], &v[4]);
                walk.fx = v[0]; walk.fy = v[1]; walk.dist = v[2]; walk.tilt = v[3]; walk.angle = v[4];
            }
            OrbitPlace();
            // (for checks) WOWENGINE_ORBIT_DRAG="px,py,dx,dy,steps": the middle button's drag round the ground point
            // (px, py), (dx, dy) pixels a step, the camera logged each step
            if (const char* e = std::getenv("WOWENGINE_ORBIT_DRAG"))
            {
                float d[5] = { walk.fx, walk.fy, 4, 0, 60 };
                std::sscanf(e, "%f,%f,%f,%f,%f", &d[0], &d[1], &d[2], &d[3], &d[4]);
                walk.pivotX = d[0]; walk.pivotY = d[1]; walk.pivotZ = WalkGround(d[0], d[1]);
                double lastZ = 0, worstStep = 0, worstOff = 0, lo = 1e18, hi = -1e18, sx0 = 0, sy0 = 0, slide = 0;
                for (int k = 0; k <= int(d[4]); k++)
                {
                    if (k > 0) OrbitDragBy(d[2], d[3]);
                    const r3d::Camera cam = PoseCamera(CurrentPose(1280, 800), 1280);
                    const double r = std::sqrt((cam.x - walk.pivotX) * (cam.x - walk.pivotX) + (cam.y - walk.pivotY) * (cam.y - walk.pivotY) + (cam.z - walk.pivotZ) * (cam.z - walk.pivotZ));
                    if (k > 0) worstStep = std::max(worstStep, std::abs(cam.z - lastZ));
                    worstOff = std::max(worstOff, double(std::abs(walk.fzOff)));
                    lo = std::min(lo, cam.z); hi = std::max(hi, cam.z);
                    lastZ = cam.z;
                    // the pivot on the screen: where it stays
                    double sx = 0, sy = 0, sd = 0;
                    cam.Project(walk.pivotX, walk.pivotY, walk.pivotZ, 1280, 800, sx, sy, sd);
                    if (k == 0) { sx0 = sx; sy0 = sy; }
                    slide = std::max(slide, std::hypot(sx - sx0, sy - sy0));
                    SDL_Log("Orbit drag %d: angle %.1f tilt %.1f, camera %.0f,%.0f,%.1f, %.1f from the pivot, looking at %.0f,%.0f (%.1f over the ground there); the pivot on the screen at %.1f,%.1f",
                            k, walk.angle, walk.tilt, cam.x, cam.y, cam.z, r, walk.fx, walk.fy, walk.fzOff, sx, sy);
                }
                SDL_Log("Orbit drag: camera height %.1f..%.1f, the most a step %.1f; the ground under the point looked at differed by up to %.1f (the height the view used to jump); the pivot moved on the screen by up to %.1f pixels",
                        lo, hi, worstStep, worstOff, slide);
            }
            SDL_Log("Walk about, from above: round %.0f,%.0f (arrows or W/A/S/D to pan, Ctrl+Left/Right or Q/E to turn, "
                    "Ctrl+Up/Down to tilt, +/- or the wheel to come closer, Home the original's way, V on foot)",
                    double(walk.fx), double(walk.fy));
        }
        // (V034-PLAN.md 4.3) [Modern] "3D Battleview": the 3D view is the battle's own, running, the fog of war kept
        // (walk.battleview set above, before the camera is placed: the limits are its)
        if (walk.battleview) WalkRun(true);
    }

    double BattleMap::OriginalDist() const
    {
        // the distance along the ground at the game's angle where the 70 degree lens shows a world unit as the
        // battle does (a pixel of the land's view)
        return double(viewW) * 0.5 / std::tan(35.0 * Pi / 180.0) * std::cos(GameTilt * Pi / 180.0);
    }

    BattleMap::Walk::Pose BattleMap::OriginalPose(double x, double y, int pictureW) const
    {
        // the battle's view looks along (0, -0.691, -0.707) (what its projection leaves out): down at 45.65 degrees;
        // a narrow lens from far away is near enough its flat projection, at its size (the picture's pixels for the
        // land's view's, so its zoom too)
        Walk::Pose p;
        p.tx = x; p.ty = y;
        p.tz = walk.texW > 0 ? WalkGround(float(x), float(y)) : 0;
        p.yaw = 270;
        p.pitch = GameTilt;
        p.fov = 8;
        p.scale = double(pictureW) / double(std::max(1, viewW));
        return p;
    }

    float BattleMap::WalkGround(float x, float y) const
    {
        if (walk.texW <= 0 || walk.texH <= 0) return 0;
        const int i = std::clamp(int(x) / Walk::Step, 0, walk.texW - 1), j = std::clamp(int(y) / Walk::Step, 0, walk.texH - 1);
        return float(walk.height[size_t(j) * size_t(walk.texW) + size_t(i)]);
    }

    BattleMap::Walk::Pose BattleMap::CurrentPose(int W, int H) const
    {
        Walk::Pose p;
        p.yaw = walk.angle;
        p.fov = 70;
        const double focal = Focal(70, W);
        if (walk.orbit)
        {
            // round the point looked at, at the tilt, from the distance along the ground
            // (the owner: "can the 3d map view match the camera perspective as the 2d view") through [Modern] "3D lens":
            // the size where it looks the same as the 70 degree lens gives it (scale, below), the camera as much farther
            // back as the lens is narrower (PoseCamera), so the battle's own view's flat look at 8, as its glide in has
            p.fov = std::clamp(setup.lens3D, 2, 90);
            p.tx = walk.fx; p.ty = walk.fy; p.tz = OrbitZ();
            p.pitch = walk.tilt;
            p.scale = focal / (double(walk.dist) / std::cos(double(walk.tilt) * Pi / 180.0));
            return p;
        }
        // on foot: the point 300 ahead of the eye
        p.pitch = -std::atan(double(walk.pitch) * double(H) / 480.0 / focal) * 180.0 / Pi;
        r3d::Camera c;
        c.yaw = p.yaw; c.pitch = p.pitch;
        double r[3], u[3], f[3];
        c.Axes(r, u, f);
        const double ez = WalkGround(walk.x, walk.y) + walk.eye;
        p.tx = walk.x + f[0] * 300; p.ty = walk.y + f[1] * 300; p.tz = ez + f[2] * 300;
        p.scale = focal / 300.0;
        return p;
    }

    r3d::Camera BattleMap::PoseCamera(const Walk::Pose& p, int W) const
    {
        r3d::Camera c;
        c.yaw = p.yaw; c.pitch = p.pitch; c.fov = p.fov;
        double r[3], u[3], f[3];
        c.Axes(r, u, f);
        const double dist = Focal(p.fov, W) / std::max(1e-6, p.scale);
        c.x = p.tx - f[0] * dist; c.y = p.ty - f[1] * dist; c.z = p.tz - f[2] * dist;
        return c;
    }

    // (round 547) V: on foot up to the view from above round the point ahead, or down onto the ground under the
    // point looked at, facing the same way; Home: the view from above back to the battle's own way and size. Gliding.
    void BattleMap::WalkSwitch()
    {
        GlideFromHere();
        if (!walk.orbit)
        {
            const double a = double(walk.angle) * Pi / 180.0;
            walk.fx = walk.x + float(std::cos(a)) * 300.0f;
            walk.fy = walk.y + float(std::sin(a)) * 300.0f;
            walk.orbit = true; walk.fly = false; walk.dist = float(OriginalDist()); walk.tilt = float(GameTilt);
            walk.fzOff = 0;
            OrbitPlace();
            return;
        }
        // on foot a little short of the point, looking at it
        const double a = double(walk.angle) * Pi / 180.0;
        walk.orbit = false;
        walk.x = walk.fx - float(std::cos(a)) * 300.0f;
        walk.y = walk.fy - float(std::sin(a)) * 300.0f;
        walk.eye = 60;
        walk.pitch = 0;
    }

    void BattleMap::OrbitHome()
    {
        GlideFromHere();
        walk.angle = 270; walk.tilt = float(GameTilt); walk.dist = float(OriginalDist());
        walk.fzOff = 0;
        OrbitPlace();
    }

    BattleMap::Walk::Pose BattleMap::ViewPose(int W, int H) const
    {
        // (round 547) the pose: the walk's or the view from above's, or a glide between it and the last one (or the
        // battle's own view); the glide eased in and out, the size blended by its ratio, the turn the short way
        Walk::Pose pose = walk.leaving ? OriginalPose(walk.entryX, walk.entryY, W) : CurrentPose(W, H);
        const bool gliding = walk.glideLeft > 0 && walk.glideTotal > 0;
        if (gliding)
        {
            const Walk::Pose from = walk.glideFromOriginal ? OriginalPose(walk.entryX, walk.entryY, W) : walk.glideFrom;
            double t = 1.0 - double(walk.glideLeft) / double(walk.glideTotal);
            t = t * t * (3 - 2 * t);
            pose = BlendPose(from, pose, t);
        }
        return pose;
    }

    BattleMap::Walk::Pose BattleMap::BlendPose(const Walk::Pose& from, const Walk::Pose& b, double t)
    {
        Walk::Pose pose = b;
        auto mix = [&](double a, double c) { return a + (c - a) * t; };
        pose.tx = mix(from.tx, b.tx); pose.ty = mix(from.ty, b.ty); pose.tz = mix(from.tz, b.tz);
        double turn = std::fmod(b.yaw - from.yaw + 540.0, 360.0) - 180.0;
        pose.yaw = from.yaw + turn * t;
        pose.pitch = mix(from.pitch, b.pitch);
        pose.fov = std::atan(mix(std::tan(from.fov * Pi / 360.0), std::tan(b.fov * Pi / 360.0))) * 360.0 / Pi;
        pose.scale = std::exp(mix(std::log(from.scale), std::log(b.scale)));
        return pose;
    }

    void BattleMap::GlideFromHere()
    {
        walk.glideFrom = ViewPose(walk.lastW > 0 ? walk.lastW : viewW, walk.lastH > 0 ? walk.lastH : viewH);
        walk.glideFromOriginal = false;
        walk.glideLeft = walk.glideTotal = Walk::GlideUpdates;
    }

    // the point looked at's height: the ground's under it and what the middle button's turn and tilt left over it
    double BattleMap::OrbitZ() const
    {
        return double(WalkGround(walk.fx, walk.fy)) + double(walk.fzOff);
    }

    // (panning, watching) the point looked at moved: a tenth of the height the turn or tilt left over the ground let go
    // a step, so the view settles back onto the ground without a jump
    void BattleMap::OrbitSettle()
    {
        walk.fzOff *= 0.9f;
        if (std::abs(walk.fzOff) < 0.05f) walk.fzOff = 0;
    }

    void BattleMap::OrbitPan(float forward, float side)
    {
        if (forward != 0 || side != 0) OrbitSettle();
        const double a = double(walk.angle) * Pi / 180.0;
        // (farther out, faster: by the eye's distance, as the ground distance was at the game's angle)
        const float k = float(double(walk.dist) / std::cos(double(walk.tilt) * Pi / 180.0) * std::cos(GameTilt * Pi / 180.0)) / 700.0f * 24.0f;
        walk.fx += float((std::cos(a) * forward - std::sin(a) * side) * k);
        walk.fy += float((std::sin(a) * forward + std::cos(a) * side) * k);
        OrbitPlace();
    }

    // (the owner: "The middle mouse button being held should allow for view rotation around the point currently
    // pointed at") from above, the middle button held: the ground point under the mouse as it went down is the pivot;
    // across, the view and the point it looks at turn round it (so it stays where it is on the screen as far as the
    // turn allows); up and down tilt the view
    bool BattleMap::WalkTurnDrag(int px, int py, bool held)
    {
        if (!held || !walk.orbit || walk.ride >= 0) { walk.turning = false; return false; }
        // (the owner: "the mouse pointer should stay in place") the mouse is read in the window's own pixels and put
        // back where the turn began after each move, so the pointer never leaves the point turned round
        SDL_Window* window = SDL_GetMouseFocus();
        float wxNow = 0, wyNow = 0;
        SDL_GetMouseState(&wxNow, &wyNow);
        if (!walk.turning)
        {
            double wx = 0, wy = 0;
            if (!WalkPick(px, py, wx, wy, nullptr, true)) { wx = walk.fx; wy = walk.fy; }
            walk.pivotX = wx; walk.pivotY = wy;
            // (the point turned round: its height kept while the button's held, as the ground was when it went down)
            walk.pivotZ = (wx == walk.fx && wy == walk.fy) ? OrbitZ() : double(WalkGround(float(wx), float(wy)));
            walk.turnPx = int(wxNow); walk.turnPy = int(wyNow);
            walk.turnWx = wxNow; walk.turnWy = wyNow;
            walk.turning = true;
            return true;
        }
        const double dx = double(wxNow) - double(walk.turnWx), dy = double(wyNow) - double(walk.turnWy);
        if (window && (wxNow != walk.turnWx || wyNow != walk.turnWy)) SDL_WarpMouseInWindow(window, walk.turnWx, walk.turnWy);
        if (dx == 0 && dy == 0) return true;
        OrbitDragBy(dx, dy);
        walk.frame.clear();
        return true;
    }

    // the middle button's drag by (dx, dy) pixels round the pivot (walk.pivotX, Y, Z)
    void BattleMap::OrbitDragBy(double dx, double dy)
    {
        // across turns round the point; up and down tilt the view round it too, the camera on a circle about it
        // (OrbitTilt: its distance from the point kept)
        if (dy != 0) OrbitTilt(float(dy) * 0.25f, walk.pivotX, walk.pivotY, walk.pivotZ);
        // (the owner: the pivot "locked until the middle mouse button is released") the turn as far as the limits let
        // it (OrbitTurnClamp), and none that would put the point looked at off the map: the limits applied afterwards
        // moved the view off the pivot
        const double want = double(walk.angle) + dx * 0.35;     // degrees a pixel
        const double turn = std::fmod(double(OrbitTurnClamp(float(std::fmod(want + 720.0, 360.0)))) - double(walk.angle) + 540.0, 360.0) - 180.0;
        const double a = turn * Pi / 180.0, c = std::cos(a), s = std::sin(a);
        const double ox = double(walk.fx) - walk.pivotX, oy = double(walk.fy) - walk.pivotY;
        const double nfx = walk.pivotX + ox * c - oy * s, nfy = walk.pivotY + ox * s + oy * c;
        if (turn != 0 && nfx >= 0 && nfy >= 0 && nfx <= walk.texW * Walk::Step - 1.0 && nfy <= walk.texH * Walk::Step - 1.0)
        {
            // (a turn round the pivot: the point looked at as high as it was, whatever the ground under it now)
            const double z = OrbitZ();
            walk.fx = float(nfx);
            walk.fy = float(nfy);
            walk.fzOff = float(z - double(WalkGround(walk.fx, walk.fy)));
            walk.angle = float(std::fmod(double(walk.angle) + turn + 360.0, 360.0));
        }
        OrbitPlace();
    }

    // (the owner: "The middle mouse up/down tilt is not radial") the view from above tilted by `degrees` round the
    // point (px, py, pz): the camera swung round it on a circle, keeping its distance from it, the view turned down by
    // as much, and the point looked at where the new view meets the ground there. It was the tilt alone, the distance
    // along the ground kept, so the camera rose and fell straight up and down over the same spot.
    void BattleMap::OrbitTilt(float degrees, double px, double py, double pz)
    {
        const double was = double(walk.tilt);
        const double now = std::clamp(was + double(degrees), double(OrbitTiltLo()), double(OrbitTiltHi()));
        if (now == was) return;
        const double a = double(walk.angle) * Pi / 180.0, ux = std::cos(a), uy = std::sin(a);
        // (the owner: the middle button's tilt "doing random crazy things with the camera height") the camera as it's
        // drawn: through [Modern] "3D lens" as much farther back as the lens is narrower than 70 degrees (CurrentPose,
        // PoseCamera), so it's that one swung round the point, else the point slid on the screen (41 pixels on the
        // skirmish's at the 3D Battleview's lens)
        const double lens = double(std::clamp(setup.lens3D, 2, 90));
        const double k = std::tan(35.0 * Pi / 180.0) / std::tan(lens * 0.5 * Pi / 180.0);
        // the camera now: k dist back along the ground from the point looked at, and as high as the tilt makes it
        const double gz = OrbitZ();
        const double cx = walk.fx - ux * walk.dist * k, cy = walk.fy - uy * walk.dist * k;
        const double cz = gz + double(walk.dist) * k * std::tan(was * Pi / 180.0);
        // from the pivot: along the view (h, the camera behind it), across it (kept), and up
        const double vx = cx - px, vy = cy - py, vz = cz - pz;
        const double h = vx * ux + vy * uy, across = vx * -uy + vy * ux;
        const double r = std::hypot(h, vz);
        const double e = std::atan2(vz, -h) + (now - was) * Pi / 180.0;
        const double h2 = -r * std::cos(e), vz2 = r * std::sin(e);
        const double nx = px + ux * h2 - uy * across, ny = py + uy * h2 + ux * across, nz = pz + vz2;
        // the view's ray down to the pivot's height (the ground there) gives the point looked at, the distance along
        // the ground the lens's k of it
        const double reachOut = std::max(1.0, (nz - pz) / std::tan(now * Pi / 180.0)), along = reachOut / k;
        // (the owner: "the tilt pivot point should be locked") a step the limits would have moved afterwards (the
        // eye too near or far, the point looked at off the map) slid the pivot on the screen: not taken
        {
            const double c = std::cos(now * Pi / 180.0), mw = walk.texW * Walk::Step - 1.0, mh = walk.texH * Walk::Step - 1.0;
            const double nfx = nx + ux * reachOut, nfy = ny + uy * reachOut;
            if (along < OrbitRangeLo * c || along > OrbitRangeHi * c || nfx < 0 || nfy < 0 || nfx > mw || nfy > mh) return;
        }
        walk.tilt = float(now);
        walk.dist = float(along);
        walk.fx = float(nx + ux * reachOut);
        walk.fy = float(ny + uy * reachOut);
        // (the point looked at is where the view meets the pivot's height: so it's kept, not the ground under it)
        walk.fzOff = float(pz - double(WalkGround(walk.fx, walk.fy)));
        OrbitPlace();
    }

    float BattleMap::OrbitTurnClamp(float angle) const
    {
        if (!walk.battleview) return angle;
        // north is 270: within 45 either side, the nearer limit for a turn past them
        const double off = std::fmod(double(angle) - 270.0 + 540.0, 360.0) - 180.0;
        return float(270.0 + std::clamp(off, -45.0, 45.0));
    }

    void BattleMap::OrbitPlace()
    {
        const float w = float(walk.texW * Walk::Step), h = float(walk.texH * Walk::Step);
        walk.fx = std::clamp(walk.fx, 0.0f, std::max(0.0f, w - 1));
        walk.fy = std::clamp(walk.fy, 0.0f, std::max(0.0f, h - 1));
        walk.tilt = std::clamp(walk.tilt, OrbitTiltLo(), OrbitTiltHi());
        walk.angle = OrbitTurnClamp(walk.angle);
        {
            const double c = std::cos(double(walk.tilt) * Pi / 180.0);
            walk.dist = std::clamp(walk.dist, float(OrbitRangeLo * c), float(OrbitRangeHi * c));
        }
        const double a = double(walk.angle) * Pi / 180.0;
        walk.x = walk.fx - float(std::cos(a)) * walk.dist;
        walk.y = walk.fy - float(std::sin(a)) * walk.dist;
        // the eye's height over the ground below it: the tilt's rise over the point looked at
        auto at = [&](float x, float y) {
            if (walk.texW <= 0 || walk.texH <= 0) return 0.0f;
            const int i = std::clamp(int(x) / Walk::Step, 0, walk.texW - 1), j = std::clamp(int(y) / Walk::Step, 0, walk.texH - 1);
            return float(walk.height[size_t(j) * size_t(walk.texW) + size_t(i)]);
        };
        const float camZ = at(walk.fx, walk.fy) + walk.fzOff + walk.dist * float(std::tan(double(walk.tilt) * Pi / 180.0));
        walk.eye = std::max(8.0f, camZ - at(walk.x, walk.y));
    }

    void BattleMap::WalkCapture()
    {
        const int pw = land.WorldWidth(), ph = land.WorldHeight();
        if (pw <= 0 || ph <= 0) return;
        std::vector<uint32_t> full(size_t(pw) * size_t(ph)), bare(full.size());
        const int keepX = scrollX, keepY = scrollY;
        // (update 341, the review) drawing steps the guns' beam and flash counters (their look only): kept, so the
        // battle looks after the pictures as it would have without them
        std::vector<std::pair<float, int>> gunLook;
        for (const Unit& u : units) for (const Gun& g : u.guns) gunLook.push_back({ g.beamPhase, g.flashFrame });
        const bool keepFog = fog.enabled;
        fog.enabled = false;            // (the whole field shown: walking is a look, not a scout)
        capturing = true;
        // the pictures drawn a view at a time, as the game draws them, and laid side by side
        const int tw = std::max(64, viewW), th = std::max(64, viewH);
        std::vector<uint32_t> tile(size_t(tw) * size_t(th));
        for (int pass = 0; pass < 2; pass++)
        {
            captureGroundOnly = pass == 0;
            std::vector<uint32_t>& into = pass == 0 ? bare : full;
            for (int y = 0; y < ph; y += th)
                for (int x = 0; x < pw; x += tw)
                {
                    scrollX = x; scrollY = y;
                    Canvas c(tile.data(), tw, th, res);
                    DrawLand(c);
                    for (int j = 0; j < th && y + j < ph; j++)
                        std::copy_n(&tile[size_t(j) * size_t(tw)], std::min(tw, pw - x), &into[size_t(y + j) * size_t(pw) + size_t(x)]);
                }
        }
        capturing = captureGroundOnly = false;
        // (update 337, a developer's) WOWENGINE_WALK_DUMP=<file.bmp>: the whole battlefield as drawn, saved, for checking
        // what stands at the map's edges (the retreat arrows) without scrolling to each
        if (const char* dump = std::getenv("WOWENGINE_WALK_DUMP"); dump && *dump)
        {
            std::vector<uint32_t> copy(full.size());
            for (size_t i = 0; i < full.size(); i++) copy[i] = full[i] | 0xFF000000u;
            WriteBmp(dump, copy.data(), pw, ph);
            SDL_Log("Walk about: the battlefield saved to %s", dump);
        }
        scrollX = keepX; scrollY = keepY;
        {
            size_t k = 0;
            for (const Unit& u : units) for (const Gun& g : u.guns) if (k < gunLook.size()) { g.beamPhase = gunLook[k].first; g.flashFrame = gunLook[k].second; k++; }
        }
        fog.enabled = keepFog;

        // the ground: each texel's height and its colour where the ground picture shows that point
        const int step = Walk::Step;
        const int depth = int((int64_t(land.Height() - 1) * land.Cell()) >> 16);
        walk.texW = pw / step;
        walk.texH = std::max(1, depth / step);
        const size_t n = size_t(walk.texW) * size_t(walk.texH);
        walk.ground.assign(n, 0xFF000000u);
        walk.height.assign(n, 0);
        walk.spanAt.assign(n, -1);
        walk.spans.clear();
        for (int j = 0; j < walk.texH; j++)
            for (int i = 0; i < walk.texW; i++)
            {
                const int wx = i * step, wy = j * step;
                const int h = land.HeightAt(wx, wy);
                const int sy = land.ProjectY(wy, h);
                const size_t k = size_t(j) * size_t(walk.texW) + size_t(i);
                walk.height[k] = int16_t(std::clamp(h, -32000, 32000));
                if (sy >= 0 && sy < ph && wx < pw) walk.ground[k] = bare[size_t(sy) * size_t(pw) + size_t(wx)] | 0xFF000000u;
            }
        // what stands: the pixels that differ from the ground picture, in connected pieces (an object, or objects
        // that touch); each piece stood up on one line of the ground, where its lowest pixel meets it, as a flat
        // cut-out (the sprite games' trick), each of its columns stacked bottom up from there
        const size_t total = size_t(pw) * size_t(ph);
        std::vector<int32_t> piece(total, -1);
        std::vector<int> pieceBottom;
        auto differs = [&](size_t at) { return ((full[at] ^ bare[at]) & 0xFFFFFF) != 0; };
        std::vector<size_t> stack;
        for (size_t at = 0; at < total; at++)
        {
            if (piece[at] >= 0 || !differs(at)) continue;
            const int32_t id = int32_t(pieceBottom.size());
            int bottom = 0;
            stack.push_back(at);
            piece[at] = id;
            while (!stack.empty())
            {
                const size_t p = stack.back();
                stack.pop_back();
                const int x = int(p % size_t(pw)), y = int(p / size_t(pw));
                bottom = std::max(bottom, y);
                const size_t next[4] = { x > 0 ? p - 1 : p, x + 1 < pw ? p + 1 : p, y > 0 ? p - size_t(pw) : p, y + 1 < ph ? p + size_t(pw) : p };
                for (size_t q : next)
                    if (q != p && piece[q] < 0 && differs(q)) { piece[q] = id; stack.push_back(q); }
            }
            pieceBottom.push_back(bottom);
        }
        for (int sx = 0; sx < pw; sx++)
        {
            int sy = ph - 1;
            while (sy >= 0)
            {
                const int32_t id = piece[size_t(sy) * size_t(pw) + size_t(sx)];
                if (id < 0) { sy--; continue; }
                const int bottom = sy;
                while (sy >= 0 && piece[size_t(sy) * size_t(pw) + size_t(sx)] == id) sy--;
                const int top = sy + 1;
                // (round 544) each column stands where it meets the ground, its own lowest pixel: a building's two
                // faces stand along its footprint's front edges, and things that touch (a base and its trees) no
                // longer stand together on the lowest line of them all (round 326 stood a piece on its lowest row)
                const int line = bottom;
                const int wy = land.ScreenYToWorldY(sx, line);
                const int i = sx / step, j = wy / step;
                if (i < 0 || j < 0 || i >= walk.texW || j >= walk.texH) continue;
                WalkSpan span;
                span.base = walk.height[size_t(j) * size_t(walk.texW) + size_t(i)];
                for (int y = line; y > bottom; y--) span.colours.push_back(0);     // (clear below this column's run)
                for (int y = bottom; y >= top; y--) span.colours.push_back(full[size_t(y) * size_t(pw) + size_t(sx)] | 0xFF000000u);
                for (int dj = 0; dj <= 1; dj++)
                {
                    if (j - dj < 0) continue;
                    const size_t k = size_t(j - dj) * size_t(walk.texW) + size_t(i);
                    int32_t& at = walk.spanAt[k];
                    if (at >= 0 && walk.spans[size_t(at)].colours.size() >= span.colours.size()) continue;
                    if (at < 0) { at = int32_t(walk.spans.size()); walk.spans.push_back(span); }
                    else walk.spans[size_t(at)] = span;
                }
            }
        }
        SDL_Log("Walk about: the field drawn (%d x %d), %d x %d texels, %zu standing columns", pw, ph, walk.texW, walk.texH, walk.spans.size());
        walk.shadowFaces.clear();
        walk.wasShadows.clear();
        WalkShadows();
        WalkShade(true);
        walk.sprites.clear();
        walk.faces.clear();
        walk.levels.clear();
        walk.bigPictures.clear();
        walk.iobMeshes.clear();
        walk.litStatic.clear(); walk.litDynamic.clear();
        walk.orderChecked = false; walk.orderWrong.clear();
        walk.frame.clear();
        walk.gpuStaticGen = NextGpuGen();
        walk.gpuDynamicGen = NextGpuGen();
        walk.wasSprites.clear();
        walk.wasFaces.clear();
        walk.prevPoseValid = false;
        if (setup.walkDrawing >= 1) WalkSprites();
    }

    void BattleMap::CaptureAlone(int ux, int uy, int w, int h, std::vector<uint32_t>& full, std::vector<uint32_t>& bare)
    {
        const int keepX = scrollX, keepY = scrollY;
        const bool keepFog = fog.enabled;
        fog.enabled = false;
        capturing = true;
        const int sy = land.ProjectY(uy, land.HeightAt(ux, uy));
        // the object's point at (w / 2, h * 2 / 3) of the box, as CaptureBox puts it
        scrollX = ux - w / 2;
        scrollY = sy - h * 2 / 3;
        full.assign(size_t(w) * size_t(h), 0);
        bare.assign(full.size(), 0);
        for (int pass = 0; pass < 2; pass++)
        {
            captureGroundOnly = pass == 0;
            Canvas c((pass == 0 ? bare : full).data(), w, h, res);
            DrawLand(c);
        }
        capturing = captureGroundOnly = false;
        fog.enabled = keepFog;
        scrollX = keepX; scrollY = keepY;
    }

    // (round 545) each standing thing drawn alone, as the battle draws it, and kept as a picture: what differs from
    // the ground's own picture, less its shadow (a pixel the ground's own, only darker), cropped to what's left
    // a standing thing's picture: the pixels drawn alone that differ from the ground's (shadows left out), cropped,
    // its point at (BoxW / 2, BoxH * 2 / 3) of the box
    void BattleMap::WalkKeep(float x, float y, const std::vector<uint32_t>& full, const std::vector<uint32_t>& bare, int BoxW, int BoxH)
    {
        Walk::Sprite sp;
        int x0 = BoxW, y0 = BoxH, x1 = -1, y1 = -1;
        std::vector<uint32_t> px(full.size(), 0);
        for (int j = 0; j < BoxH; j++)
            for (int i = 0; i < BoxW; i++)
            {
                const size_t at = size_t(j) * BoxW + size_t(i);
                const uint32_t f = full[at] & 0xFFFFFF, b = bare[at] & 0xFFFFFF;
                if (f == b) continue;
                // a shadow: each channel the ground's, scaled down alike
                const int fr = int(f >> 16), fg = int((f >> 8) & 255), fb = int(f & 255);
                const int br = int(b >> 16), bg = int((b >> 8) & 255), bb = int(b & 255);
                if (fr <= br && fg <= bg && fb <= bb && br + bg + bb > 30)
                {
                    const double k = double(fr + fg + fb) / double(br + bg + bb);
                    const bool alike = std::abs(fr - br * k) < 10 && std::abs(fg - bg * k) < 10 && std::abs(fb - bb * k) < 10;
                    if (alike && k > 0.25 && k < 0.97) continue;
                }
                px[at] = 0xFF000000u | f;
                x0 = std::min(x0, i); x1 = std::max(x1, i); y0 = std::min(y0, j); y1 = std::max(y1, j);
            }
        if (x1 < 0) return;
        // (the owner: "some tree and other textures have too much cut out of them ... the chimneys for example look
        // like they have rusted away rather then solid tubes") a pixel of the thing that happens to be the ground's
        // colour there, or a darker one like it, was taken for the ground or its shadow and cut out. One left out
        // with the thing's own pixels close on both sides (4 across, or 4 up and down) is a hole in it, not ground:
        // put back (as drawn), from the cut as it was, so the fill doesn't grow into the shadow beside it
        {
            constexpr int Reach = 4;
            const std::vector<uint32_t> kept = px;
            auto on = [&](int i, int j) { return i >= 0 && j >= 0 && i < BoxW && j < BoxH && kept[size_t(j) * BoxW + size_t(i)] != 0; };
            for (int j = y0; j <= y1; j++)
                for (int i = x0; i <= x1; i++)
                {
                    const size_t at = size_t(j) * BoxW + size_t(i);
                    if (kept[at] != 0 || (full[at] & 0xFFFFFF) == 0) continue;
                    bool l = false, r = false, u = false, d = false;
                    for (int k = 1; k <= Reach; k++)
                    {
                        l = l || on(i - k, j); r = r || on(i + k, j);
                        u = u || on(i, j - k); d = d || on(i, j + k);
                    }
                    if ((l && r) || (u && d)) px[at] = 0xFF000000u | (full[at] & 0xFFFFFF);
                }
        }
        sp.w = x1 - x0 + 1; sp.h = y1 - y0 + 1;
        sp.ax = BoxW / 2 - x0; sp.ay = BoxH * 2 / 3 - y0;
        sp.px.resize(size_t(sp.w) * size_t(sp.h));
        for (int j = 0; j < sp.h; j++)
            std::copy_n(&px[size_t(y0 + j) * BoxW + size_t(x0)], sp.w, &sp.px[size_t(j) * size_t(sp.w)]);
        sp.x = x; sp.y = y;
        sp.z = float(land.HeightAt(int(x), int(y)));
        walk.sprites.push_back(std::move(sp));
    }

    // (the owner: "why do some of the buildings have strange brighter top parts of them? ... about 2 3rds up on about
    // 80% of them") a box (BoxIobMesh) cuts across the picture's patches: its roof is a guess at where the picture's
    // roof ends, and was lit from its slope to the sun, its front likewise, so the top storey under the guessed roof
    // showed the roof's light (sector 30's terrace boxes: 8 levels from the battle's on average, the top quarter to
    // half brighter, the rest darker; WOWENGINE_WALK_LIGHTS). Now its faces take the picture as the battle draws it,
    // each pixel at its own patch's light, dithered as the battle's: in the 3D view as in the battle's.
    const std::vector<uint32_t>* BattleMap::WalkLitPicture(const ViewObject& o, const IobMesh& mesh, const ShadeTable& shade,
                                                           const std::vector<uint8_t>& lights)
    {
        auto& store = walk.litUnits ? walk.litDynamic : walk.litStatic;
        Walk::LitKey key{ static_cast<const void*>(o.model), static_cast<const void*>(&shade), lights };
        if (auto it = store.find(key); it != store.end()) return &it->second;
        const int w = mesh.picture.width, h = mesh.picture.height;
        if (w <= 0 || h <= 0) return nullptr;
        int minX = 0, minY = 0;
        const std::vector<int> owner = IobPictureOwners(o.model->model, mesh, &minX, &minY);
        std::vector<uint32_t> drawn(size_t(w) * size_t(h), 0);
        const TerrainView::Target t{ drawn.data(), w, 0, 0, w, h };
        IsoObject::Draw(o.model->model, lights, -minX, -minY, shade, dither, t);
        std::vector<uint32_t> px(drawn.size(), 0);
        for (size_t k = 0; k < px.size(); k++) if (owner[k] >= 0) px[k] = 0xFF000000u | (drawn[k] & 0xFFFFFF);
        // the cracks filled as the picture's (twice, from a drawn neighbour)
        for (int pass = 0; pass < 2; pass++)
        {
            std::vector<uint32_t> next = px;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                {
                    if (px[size_t(y) * size_t(w) + size_t(x)]) continue;
                    static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
                    for (int n = 0; n < 4; n++)
                    {
                        const int xx = x + dx[n], yy = y + dy[n];
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        if (const uint32_t c = px[size_t(yy) * size_t(w) + size_t(xx)]) { next[size_t(y) * size_t(w) + size_t(x)] = c; break; }
                    }
                }
            px.swap(next);
        }
        return &store.emplace(std::move(key), std::move(px)).first->second;
    }

    // (the owner: "the ones further from the camera should be drawn before the ones closer ... same with units") an
    // object's place in the battle's drawing order: its key (RekeyViews: its y and its depth, the battle's sort) at
    // its x; its foot the point its faces' depths are taken from
    r3d::Order BattleMap::WalkOrderOf(const ViewObject& o) const
    {
        double x = o.x, y = o.y, lift = 0;
        if (o.unit >= 0 && size_t(o.unit) < units.size()) { const Unit& u = units[size_t(o.unit)]; x = u.x; y = u.y; lift = u.drive.lift; }
        else if (o.prop >= 0 && size_t(o.prop) < props.size()) { const Prop& p = props[size_t(o.prop)]; x = p.x; y = p.y; lift = p.z; }
        else if (o.wof) y = o.wof->WorldY();
        else
        {
            // (a building's or scenery's own: its foot as the 3D view puts it)
            double fx = o.x, fy = o.y, fz = 0, l = 0;
            WalkIobFoot(o, fx, fy, fz, l);
            x = fx; y = fy;
        }
        r3d::Order r;
        r.kx = r.rx = float(x);
        r.ky = float(o.key);
        r.ry = float(y);
        r.rz = float(WalkGround(float(x), float(y)) + lift);
        return r;
    }

    // every sprite and face not given its order where it was made: its unit's (its objects' nearest key) or its
    // prop's, else its own point's
    void BattleMap::WalkOrders()
    {
        std::vector<int> unitObj(units.size(), -1), propObj(props.size(), -1);
        for (size_t k = 0; k < objects.size(); k++)
        {
            const ViewObject& o = objects[k];
            if (o.light >= 0 || o.effect >= 0) continue;
            if (o.unit >= 0 && size_t(o.unit) < units.size())
            {
                int& at = unitObj[size_t(o.unit)];
                if (at < 0 || o.key > objects[size_t(at)].key) at = int(k);
            }
            if (o.prop >= 0 && size_t(o.prop) < props.size())
            {
                int& at = propObj[size_t(o.prop)];
                if (at < 0 || o.key > objects[size_t(at)].key) at = int(k);
            }
        }
        auto orderFor = [&](int unit, int prop, double x, double y, double z, r3d::Order& out) {
            if (unit >= 0 && size_t(unit) < units.size() && unitObj[size_t(unit)] >= 0) { out = WalkOrderOf(objects[size_t(unitObj[size_t(unit)])]); return; }
            if (prop >= 0 && size_t(prop) < props.size() && propObj[size_t(prop)] >= 0) { out = WalkOrderOf(objects[size_t(propObj[size_t(prop)])]); return; }
            if (unit >= 0 && size_t(unit) < units.size()) { x = units[size_t(unit)].x; y = units[size_t(unit)].y; }
            else if (prop >= 0 && size_t(prop) < props.size()) { x = props[size_t(prop)].x; y = props[size_t(prop)].y; }
            out = {};
            out.kx = out.rx = float(x); out.ky = out.ry = float(y); out.rz = float(z);
        };
        for (Walk::Sprite& sp : walk.sprites)
            if (!sp.ordered) { orderFor(sp.unit, sp.prop, sp.x, sp.y, sp.z, sp.order); sp.ordered = true; }
        for (Walk::ModelFace& m : walk.faces)
            if (!m.ordered) { orderFor(m.unit, m.prop, m.v[0].x, m.v[0].y, m.v[0].z, m.order); m.ordered = true; }
    }

    void BattleMap::WalkSprites()
    {
        std::vector<uint32_t> full, bare;
        walk.pictures.clear();
        walk.faceLights = FaceLights();
        // (round 548) the props first, kept while the battle runs; then the units, made again each update
        WalkProps(full, bare);
        walk.staticSprites = walk.sprites.size();
        walk.staticFaces = walk.faces.size();
        walk.propsAlive = 0;
        walk.propAlive.assign(props.size(), 0);
        for (size_t i = 0; i < props.size(); i++) { walk.propsAlive += props[i].alive; walk.propAlive[i] = props[i].alive; }
        WalkUnits(full, bare);
        int fitted = 0, given = 0;
        for (const auto& [k, m] : walk.iobMeshes) { fitted += m.ok && m.scale != 1; given += m.ok && m.scale == 1; }
        SDL_Log("Walk about: %zu standing things drawn as pictures for the 3D view, %zu model faces; "
                "%zu building models, %d as meshes fitted to their pictures, %d from the texture pack's OBJs",
                walk.sprites.size(), walk.faces.size(), walk.iobMeshes.size(), fitted, given);
    }

    void BattleMap::WalkUnits(std::vector<uint32_t>& full, std::vector<uint32_t>& bare)
    {
        // (the units' faces all made again: their lit pictures with them)
        walk.litDynamic.clear();
        walk.litUnits = true;
        struct Done { bool& on; ~Done() { on = false; } } done{ walk.litUnits };
        for (size_t i = 0; i < units.size(); i++)
        {
            const Unit& u = units[i];
            if (!u.started || u.hidden || u.under) continue;
            if (walk.battleview && u.fogged) continue;      // ("3D Battleview") the other side's unseen, as in the battle
            if (setup.walkDrawing == 2 && u.wof) { WalkModels(int(i)); continue; }
            if (setup.walkDrawing >= 3)
            {
                // (round 547) every part a model (its WOF, or a building's mesh that fits), else its picture
                bool any = false, all = true;
                for (const ViewObject& o : objects)
                {
                    if (o.unit != int(i)) continue;
                    if (o.wof) any |= !o.wof->Shadow();
                    // (a box is a terrace's stand-in: a building's part as one is stretched out of shape)
                    else if (o.model) { any = true; const IobMesh* m = WalkIobMesh(o.model); all = all && m && m->ok && !m->box; }
                }
                if (any && all)
                {
                    WalkModels(int(i));
                    const size_t had = walk.faces.size();
                    for (const ViewObject& o : objects) if (o.unit == int(i) && o.model) WalkIob(o);
                    for (size_t k = had; k < walk.faces.size(); k++) walk.faces[k].unit = int(i);
                    continue;
                }
            }
            // nothing of its own in the battle's view (a laser fence: its posts are units of their own, its wires
            // WalkWires): its picture would be empty, so none is taken
            if (std::none_of(objects.begin(), objects.end(), [&](const ViewObject& o) { return o.unit == int(i); })) continue;
            walk.pictures["unit type " + std::to_string(u.type)]++;
            if (std::getenv("WOWENGINE_WALK_WHY"))
            {
                // (diagnostic) why this unit is a picture: its parts, each a WOF (a shadow?), an IOB (its mesh fits?), or neither
                static std::set<int> told;
                if (told.insert(u.type).second)
                {
                    std::string parts;
                    for (const ViewObject& o : objects)
                    {
                        if (o.unit != int(i)) continue;
                        if (o.wof) parts += o.wof->Shadow() ? " wof-shadow" : " wof";
                        else if (o.model) { const IobMesh* m = WalkIobMesh(o.model); parts += m && m->ok ? " iob-fits" : " iob-no-fit"; }
                        else parts += " sprite";
                        if (o.model)
                        {
                            const IobMesh* m = WalkIobMesh(o.model);
                            parts += "(" + std::to_string(m ? m->faces.size() : 0) + " faces, " + std::to_string(o.model->model.patches.size()) +
                                     " patches, " + walk.iobSource[o.model] + ")";
                        }
                    }
                    parts += " at " + std::to_string(int(u.x)) + "," + std::to_string(int(u.y));
                    int gtype = -1, gclass = -1;
                    if (setup.units) if (auto t = setup.units->find(u.type); t != setup.units->end()) { gtype = t->second.field28; if (const GType* g = res.FindGType(gtype)) gclass = g->gclass; }
                    SDL_Log("Walk about: unit type %d (%s, graphic %d class %d) drawn as a picture; its parts:%s", u.type, RideTypeName(u.type).c_str(), gtype, gclass, parts.empty() ? " none in the view" : parts.c_str());
                }
            }
            // (the owner: "half of the houses of parliament are missing") a building's parts reach past the usual box
            // (Parliament, the factories), so its box is grown to hold all of its models' pictures
            int boxW = Walk::BoxW, boxH = Walk::BoxH;
            const int sy = land.ProjectY(int(u.y), land.HeightAt(int(u.x), int(u.y)));
            for (const ViewObject& o : objects)
            {
                if (o.unit != int(i) || !o.model) continue;
                const IobMesh* m = WalkIobMesh(o.model);
                if (!m) continue;
                constexpr int Spare = 32;       // the picture's own first column and row, not at its patches' (0, 0)
                const int left = o.x - IsoObject::HalfWidth(o.model->model) - Spare, right = left + m->picture.width + 2 * Spare;
                const int top = o.y + IsoObject::OffsetY(o.model->model) - Spare, bottom = top + m->picture.height + 2 * Spare;
                boxW = std::max(boxW, 2 * std::max(int(u.x) - left, right - int(u.x)));
                boxH = std::max({ boxH, (sy - top) * 3 / 2 + 3, (bottom - sy) * 3 + 3 });
            }
            const uint64_t captureStarted = SDL_GetTicksNS();
            captureUnit = int(i);
            CaptureAlone(int(u.x), int(u.y), boxW, boxH, full, bare);
            captureUnit = -1;
            walk.captureNs += SDL_GetTicksNS() - captureStarted;
            const size_t had = walk.sprites.size();
            WalkKeep(u.x, u.y, full, bare, boxW, boxH);
            if (walk.sprites.size() > had) walk.sprites.back().unit = int(i);
        }
        WalkModels(-1);     // (the owner: "bridges seem to be missing") the bridges, made again with the units: one can go
        WalkWires();
        WalkBeams();
        WalkKeys();
        WalkOrders();
    }

    // (the owner: "Some weapon effects are invisible") the guns' own visuals, which the battle draws with its view
    // (BuildBeams, 0x495180 / 0x495280) and the 3D view had left out: a firing gun's (state 2) beam from its point to
    // the point aimed at (a rocket's or mortar's only its record's reach plus 0-4), four quads of its type's atlas cells
    // widening from record 12's +0xA to +0xC, each here two crossed strips so it shows from any side; and the shells'
    // glow at the target (GType 0xFF at 50%). The gun's point moves with its unit's upright pose (WalkUpright).
    void BattleMap::WalkBeams()
    {
        if (!setup.units || !setup.weapons) return;
        int firing = 0;     // (WOWENGINE_WALK_WHY) the beams drawn, the last from (lastX, lastY) to (lastTx, lastTy)
        int lastX = 0, lastY = 0, lastTx = 0, lastTy = 0, lastType = 0;
        walk.fxBeams.clear();
        const bool fxReplace = WalkFxReplace();
        for (size_t ui = 0; ui < units.size(); ui++)
        {
            const Unit& u = units[ui];
            if (u.fogged || u.hidden || !u.started || u.under) continue;
            Upright up;
            bool upMade = false;
            for (size_t gi = 0; gi < u.guns.size(); gi++)
            {
                const Gun& g = u.guns[gi];
                int flash = 0;
                const Sprite* glow = g.cls == 0 ? res.GetSprite(0xFF) : nullptr;
                if (glow && glow->FrameCount() > 0)
                {
                    flash = g.flashFrame % glow->FrameCount();
                    g.flashFrame = (g.flashFrame + 1) % glow->FrameCount();
                }
                if (g.state != 2) continue;
                auto gt = setup.units->find(g.type);
                if (gt == setup.units->end() || !gt->second.field28) continue;
                const GType* gg = res.FindGType(gt->second.field28);
                if (!gg || gg->gclass != 6) continue;
                const std::vector<uint8_t>* atlas = res.GetRaw(gt->second.field28);
                if (!atlas || atlas->size() < 256) continue;
                auto st = slotTables.find(gg->paletteSlot);
                const ShadeTable* shade = st != slotTables.end() ? &st->second : res.GetShade(gg->paletteSlot);
                if (!shade || shade->Levels() <= 0) continue;
                auto lv = walk.levels.find(shade);
                if (lv == walk.levels.end())
                {
                    std::vector<const uint32_t*> l;
                    for (int k = 0; k < shade->Levels(); k++) l.push_back(shade->Level(k));
                    lv = walk.levels.emplace(shade, std::move(l)).first;
                }
                const int level = std::clamp((gt->second.fieldA1 & 0xFFFF) >> 2, 0, shade->Levels() - 1);
                auto w = setup.weapons->find(g.type);
                const double w1 = w != setup.weapons->end() ? double(int16_t(w->second[5])) : 0;
                const double w2 = w != setup.weapons->end() ? double(int16_t(w->second[6])) : 0;
                int frames[4];
                for (int i = 0; i < 4; i++) frames[i] = int(double(int64_t(gt->second.counterFrame) * 16 + i) + g.beamPhase);
                g.beamPhase = g.beamPhase + 4.0f;
                if (g.beamPhase == 16.0f) g.beamPhase = 0;
                firing++; lastType = g.type; lastX = g.x; lastY = g.y; lastTx = g.tx; lastTy = g.ty;
                if (!upMade) { up = WalkUpright(int(ui)); upMade = true; }
                double ax = g.x, ay = g.y, az = g.z;
                up.Move(ax, ay, az);
                double bx = g.tx, by = g.ty, bz = g.tz;
                double dx = bx - ax, dy = by - ay, dz = bz - az;
                double len = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (!(len > 1e-6)) continue;
                if (setup.effects3D > 0)
                    walk.fxBeams.push_back({ { float(ax), float(ay), float(az) }, { float(bx), float(by), float(bz) }, g.type, uint32_t(u.id) * 16u + uint32_t(gi) });
                if (fxReplace) continue;        // (the shader's effect stands for the battle's own picture)
                // the rockets' and mortars': their record's reach (plus 0 to 4, from the gun and the update), not the target
                if ((g.cls == 1 || g.cls == 2) && w != setup.weapons->end())
                    if (const int reach = int16_t(w->second[7]) + int((uint32_t(g.flashFrame) * 2654435761u + uint32_t(ticks) * 40503u + uint32_t(g.type)) >> 29) % 5; reach > 0)
                    {
                        dx *= reach / len; dy *= reach / len; dz *= reach / len;
                        len = double(reach);
                        bx = ax + dx; by = ay + dy; bz = az + dz;
                    }
                const double fx = dx / len, fy = dy / len, fz = dz / len;
                // across: level and square to the beam (else the world's x), and the other way, square to both
                double sx = -fy, sy = fx, sz = 0;
                double sl = std::hypot(sx, sy);
                if (sl < 1e-6) { sx = 1; sy = 0; sl = 1; }
                sx /= sl; sy /= sl;
                const double tx = fy * sz - fz * sy, ty = fz * sx - fx * sz, tz = fx * sy - fy * sx;
                for (int i = 0; i < 4; i++)
                {
                    const double t0 = i * 0.25, t1 = (i + 1) * 0.25;
                    const double h0 = w1 + (w2 - w1) * t0, h1 = w1 + (w2 - w1) * t1;
                    const double n0[3] = { ax + dx * t0, ay + dy * t0, az + dz * t0 }, n1[3] = { ax + dx * t1, ay + dy * t1, az + dz * t1 };
                    const int f = frames[i];
                    // (0x49D7E0: the cell at row f / 16 of 16-pixel rows, column f % 16; the atlas can be taller than 256)
                    const int cu = (f % 16) * 16, cv = (f / 16) * 16;
                    for (int strip = 0; strip < 2; strip++)
                    {
                        const double px = strip ? tx : sx, py = strip ? ty : sy, pz = strip ? tz : sz;
                        auto corner = [&](const double* c, double h, double side, double cu0, double cv0) {
                            r3d::Vertex v;
                            v.x = c[0] + px * h * side; v.y = c[1] + py * h * side; v.z = c[2] + pz * h * side;
                            v.u = cu0; v.v = cv0;
                            v.light = 4.0 * level;
                            return v;
                        };
                        // DrawAtlasQuad's corners: the cell's far corners at the far end, (0, 0) near on the + side
                        const r3d::Vertex q0 = corner(n1, h1, -1, cu + 16, cv + 16), q1 = corner(n1, h1, 1, cu + 16, cv);
                        const r3d::Vertex q2 = corner(n0, h0, 1, cu, cv), q3 = corner(n0, h0, -1, cu, cv + 16);
                        const r3d::Vertex tri[2][3] = { { q0, q2, q1 }, { q0, q3, q2 } };
                        for (int k = 0; k < 2; k++)
                        {
                            Walk::ModelFace m;
                            for (int c = 0; c < 3; c++) m.v[c] = tri[k][c];
                            m.tex.px = atlas->data();
                            m.tex.size = atlas->size();
                            m.tex.levels = lv->second.data();
                            m.tex.levelCount = int(lv->second.size());
                            m.tex.masked = true;
                            m.tex.width = 256; m.tex.wrap = false;
                            m.tex.u0 = cu; m.tex.u1 = cu + 15; m.tex.v0 = cv; m.tex.v1 = cv + 15;
                            m.unit = int(ui);
                            m.id = 0x70000000 | int(gi) << 8 | i << 2 | strip << 1 | k;
                            walk.faces.push_back(m);
                        }
                    }
                }
                // the shells' glow at the target, at 50%
                if (glow && glow->FrameCount() > 0)
                    if (const IndexedImage* image = res.GetFrame(0xFF, flash); image && image->width > 0 && image->height > 0)
                        if (const GType* gl = res.FindGType(0xFF); gl)
                            if (const ShadeTable* gs = res.GetShade(gl->paletteSlot); gs && gs->Levels() > 0)
                            {
                                const uint32_t* colours = gs->Level(std::clamp(level, 0, gs->Levels() - 1));
                                Walk::Sprite sp;
                                sp.w = image->width; sp.h = image->height;
                                sp.ax = gl->hotX; sp.ay = gl->hotY;
                                sp.px.assign(size_t(sp.w) * size_t(sp.h), 0);
                                for (size_t k = 0; k < sp.px.size(); k++)
                                    if (const uint8_t c = image->pixels[k]; c) sp.px[k] = 0xFF000000u | (colours[c] & 0xFFFFFF);
                                sp.half = true;
                                sp.x = float(bx); sp.y = float(by); sp.z = float(bz);
                                sp.key = int64_t(2) << 32 | int64_t(u.id) << 8 | int64_t(gi);
                                walk.sprites.push_back(std::move(sp));
                            }
            }
        }
        if (firing > 0 && std::getenv("WOWENGINE_WALK_WHY")) SDL_Log("Walk about: %d guns' firing drawn in 3D (tick %d), the last from %d,%d to %d,%d (type %d)", firing, ticks, lastX, lastY, lastTx, lastTy, lastType);
    }

    bool BattleMap::WalkKeyHeld(int key, bool orbit)
    {
        switch (key)
        {
        case SDLK_UP: case SDLK_DOWN: case SDLK_LEFT: case SDLK_RIGHT:
        case SDLK_W: case SDLK_S: case SDLK_A: case SDLK_D:
        case SDLK_PAGEUP: case SDLK_PAGEDOWN:
            break;
        case SDLK_Q: case SDLK_E:
            if (!orbit) return false;
            break;
        default:
            return false;
        }
        const bool* keys = SDL_GetKeyboardState(nullptr);
        const SDL_Scancode sc = SDL_GetScancodeFromKey(SDL_Keycode(key), nullptr);
        return keys && sc != SDL_SCANCODE_UNKNOWN && keys[sc];
    }

    // (the owner: "fences and objects drastically shift positions") a unit gone takes its place in the units' list
    // from all after it, so the frames between two remakings paired each later unit with the one before's last place:
    // the units' pictures and faces are keyed by their units' ids as they're made, and paired by that
    void BattleMap::WalkKeys()
    {
        for (size_t i = walk.staticSprites; i < walk.sprites.size(); i++)
        {
            Walk::Sprite& sp = walk.sprites[i];
            if (sp.unit >= 0 && size_t(sp.unit) < units.size()) sp.key = units[size_t(sp.unit)].id;
        }
        for (size_t i = walk.staticFaces; i < walk.faces.size(); i++)
        {
            Walk::ModelFace& m = walk.faces[i];
            if (m.unit >= 0 && size_t(m.unit) < units.size()) m.key = units[size_t(m.unit)].id;
        }
    }

    // (the owner: "draw the fences as 3D models") the laser fences' wires as DrawWires has them: from each finished
    // post whose previous post stands, its three or four lines, each end the given screen rows above that post's
    // ground (a row HeightPerRow of height), each a thin strip upright and one flat, so it shows from any side
    void BattleMap::WalkWires()
    {
        walk.wires.clear();
        struct Set { int count; int from[4], to[4]; uint32_t colour; };
        auto setOf = [&](int post) -> Set {
            auto six = [](int r, int g, int b) { return uint32_t((r * 255 + 31) / 63) << 16 | uint32_t((g * 255 + 31) / 63) << 8 | uint32_t((b * 255 + 31) / 63); };
            switch (post)       // (Fences.cpp's WiresOf)
            {
            case 464: case 695: return { 3, { -16, -4, -16 }, { -16, -4, -4 }, 0 };
            case 694: return { 4, { -16, -4, -16, -4 }, { -16, -4, -4, -16 }, 0 };
            case 465: return { 3, { -16, -10, -4 }, { -16, -10, -4 }, six(16, 16, 45) };
            case 466: return { 3, { -16, -10, -4 }, { -16, -10, -4 }, six(45, 16, 16) };
            case 467: return { 3, { -16, -10, -4 }, { -16, -10, -4 }, six(32, 16, 45) };
            default: return { 0, {}, {}, 0 };
            }
        };
        constexpr double Half = 0.75;       // half a wire's thickness (world units: about the battle's one pixel)
        for (const Unit& u : units)
        {
            if (u.fenceOf < 0 || u.prevPost < 0 || u.fogged) continue;
            const Unit* prev = nullptr;
            for (const Unit& o : units) if (o.id == u.prevPost) { prev = &o; break; }
            if (!prev || double(Progress(u)) <= 0.9999) continue;
            const Set w = setOf(u.type);
            const double ax = u.x, ay = u.y, bx = prev->x, by = prev->y;
            const double ga = WalkGround(u.x, u.y), gb = WalkGround(prev->x, prev->y);
            double sx = by - ay, sy = -(bx - ax);       // across the wire, on the ground
            const double len = std::hypot(sx, sy);
            if (len < 1e-6) continue;
            sx = sx / len * Half; sy = sy / len * Half;
            for (int k = 0; k < w.count; k++)
            {
                const double za = ga - w.from[k] * double(HeightPerRow), zb = gb - w.to[k] * double(HeightPerRow);
                auto vtx = [](double x, double y, double z) { r3d::Vertex v; v.x = x; v.y = y; v.z = z; return v; };
                // upright, then flat
                const r3d::Vertex up[4] = { vtx(ax, ay, za - Half), vtx(bx, by, zb - Half), vtx(bx, by, zb + Half), vtx(ax, ay, za + Half) };
                const r3d::Vertex flat[4] = { vtx(ax - sx, ay - sy, za), vtx(bx - sx, by - sy, zb), vtx(bx + sx, by + sy, zb), vtx(ax + sx, ay + sy, za) };
                for (const r3d::Vertex* q : { up, flat })
                {
                    Walk::Wire t1, t2;
                    t1.v[0] = q[0]; t1.v[1] = q[1]; t1.v[2] = q[2];
                    t2.v[0] = q[0]; t2.v[1] = q[2]; t2.v[2] = q[3];
                    t1.colour = t2.colour = 0xFF000000u | w.colour;
                    t1.ax = t2.ax = float((ax + bx) * 0.5); t1.ay = t2.ay = float((ay + by) * 0.5);
                    t1.order.kx = t1.order.rx = t1.ax; t1.order.ky = t1.order.ry = t1.ay; t1.order.rz = float((za + zb) * 0.5);
                    t2.order = t1.order;
                    walk.wires.push_back(t1);
                    walk.wires.push_back(t2);
                }
            }
        }
        if (std::getenv("WOWENGINE_WALK_WHY") && !walk.wires.empty())
            SDL_Log("Walk about: %zu wire triangles, the first at %.0f,%.0f", walk.wires.size(), walk.wires[0].ax, walk.wires[0].ay);
    }

    void BattleMap::WalkProps(std::vector<uint32_t>& full, std::vector<uint32_t>& bare, const std::vector<uint8_t>* only)
    {
        std::vector<const ViewObject*> propObject(props.size(), nullptr);
        for (const ViewObject& o : objects)
            if (o.prop >= 0 && size_t(o.prop) < props.size() && o.model && !propObject[size_t(o.prop)]) propObject[size_t(o.prop)] = &o;
        for (size_t i = 0; i < props.size(); i++)
        {
            const Prop& p = props[i];
            if (!p.alive) continue;
            if (only && (i >= only->size() || !(*only)[i])) continue;      // (MODERN, the map edit panel: only those edited)
            // (round 547) a building or a piece of scenery as its mesh, where its model has one
            const size_t hadFaces = walk.faces.size();
            // (MODERN, the map edit panel) another type's model drawn in its place in 3D, turned as it is
            if (setup.walkDrawing >= 3 && propObject[i] && p.look > 0)
                if (auto lu = setup.units->find(p.look); lu != setup.units->end())
                    if (const IsoModel* lm = SceneryModel(lu->second.field28, p.heading, p.pitch, p.bank))
                    {
                        ViewObject as = *propObject[i];
                        as.model = lm;
                        if (WalkIob(as))
                        {
                            for (size_t k = hadFaces; k < walk.faces.size(); k++) walk.faces[k].prop = int(i);
                            continue;
                        }
                    }
            if (setup.walkDrawing >= 3 && propObject[i] && WalkIob(*propObject[i]))
            {
                for (size_t k = hadFaces; k < walk.faces.size(); k++) walk.faces[k].prop = int(i);
                continue;
            }
            {
                std::string name = "scenery type " + std::to_string(p.type);
                if (propObject[i] && propObject[i]->model)
                    for (const auto& [k, m] : models) if (&m == propObject[i]->model) { if (const GType* gt = res.FindGType(k & ~OtherModelKey)) name = gt->file; break; }
                if (p.tree) name += " (a tree)";
                walk.pictures[name]++;
            }
            captureOneProp = int(i);
            CaptureAlone(int(p.x), int(p.y), Walk::BoxW, Walk::BoxH, full, bare);
            captureOneProp = -1;
            const size_t had = walk.sprites.size();
            WalkKeep(p.x, p.y, full, bare, Walk::BoxW, Walk::BoxH);
            for (size_t k = had; k < walk.sprites.size(); k++) { walk.sprites[k].crossed = true; walk.sprites[k].prop = int(i); }
        }
    }

    // (round 548) the flying objects (bursts, smoke, shells) as pictures standing in the air where they are, each its
    // sprite's frame through its colours as the battle draws it; the see-through ones (the bursts and smoke, the
    // battle's 50% blend) drawn half over what's behind them, after everything solid
    void BattleMap::WalkEffects()
    {
        const bool fxReplace = WalkFxReplace();
        // (the owner: "the escape arrows are missing in the 3d view") the retreat arrows: plain pictures, no effect's,
        // standing at their points
        int arrowSprite = 0;
        if (auto u = setup.units->find(0x3DB); u != setup.units->end()) arrowSprite = u->second.field28;
        for (const ViewObject& o : objects)
        {
            if (arrowSprite && o.sprite == arrowSprite && o.effect < 0 && o.unit < 0 && o.prop < 0)
            {
                const IndexedImage* image = res.GetFrame(o.sprite, o.frame);
                const GType* g = res.FindGType(o.sprite);
                const ShadeTable* shade = ShadeFor(o);
                if (!image || !g || !shade || shade->Levels() <= 0 || image->width <= 0 || image->height <= 0) continue;
                const uint32_t* colours = shade->Level(std::clamp(o.level >= 0 ? o.level : 0, 0, shade->Levels() - 1));
                Walk::Sprite sp;
                sp.w = image->width; sp.h = image->height;
                sp.ax = g->hotX; sp.ay = g->hotY;
                sp.px.assign(size_t(sp.w) * size_t(sp.h), 0);
                for (size_t k = 0; k < sp.px.size(); k++)
                    if (const uint8_t c = image->pixels[k]; c) sp.px[k] = 0xFF000000u | (colours[c] & 0xFFFFFF);
                const int ay = o.key - 1;       // (SetUpReinforcements' key: its point's y + 1)
                sp.x = float(o.x); sp.y = float(ay); sp.z = float(land.HeightAt(o.x, ay));
                sp.key = int64_t(3) << 32 | int64_t(o.x) << 16 | int64_t(ay);
                walk.sprites.push_back(std::move(sp));
                continue;
            }
            if (!o.sprite || o.effect < 0 || size_t(o.effect) >= effects.size()) continue;
            const Effect& e = effects[size_t(o.effect)];
            if (!e.alive) continue;
            // ("3D effects" in their place) no picture of the shells and fires the shader draws; the gas clouds'
            // and the air bombs' stay
            if (fxReplace)
            {
                Walk::FxHot hot;
                if (e.kind == EffectKind::Shell ? !IsGas(e.type) && (e.gun < 1003 || e.gun > 1005) : WalkFxHot(o, hot) || WalkFxSoft(o, hot)) continue;
            }
            const int frame = e.counter >> 8;
            const IndexedImage* image = res.GetFrame(o.sprite, frame);
            const GType* g = res.FindGType(o.sprite);
            const ShadeTable* shade = ShadeFor(o);
            if (!image || !g || !shade || image->width <= 0 || image->height <= 0) continue;
            int level = o.level >= 0 ? o.level : 0;
            if (o.level < 0)
                if (auto et = setup.units->find(e.type); et != setup.units->end()) level = (et->second.fieldA1 & 0xFFFF) >> 2;
            level = std::clamp(level, 0, std::max(0, shade->Levels() - 1));
            const uint32_t* colours = shade->Level(level);
            const bool seeThrough = e.kind == EffectKind::Animated || e.kind == EffectKind::Smoke;
            auto key = std::make_tuple(o.sprite, frame, colours, seeThrough);
            auto pic = walk.effectPics.find(key);
            if (pic == walk.effectPics.end())
            {
                Walk::Sprite sp;
                sp.w = image->width; sp.h = image->height;
                sp.ax = g->hotX; sp.ay = g->hotY;
                sp.px.assign(size_t(sp.w) * size_t(sp.h), 0);
                for (int y = 0; y < sp.h; y++)
                    for (int x = 0; x < sp.w; x++)
                    {
                        const uint8_t c = image->pixels[size_t(y) * size_t(sp.w) + size_t(x)];
                        if (c == 0) continue;
                        sp.px[size_t(y) * size_t(sp.w) + size_t(x)] = 0xFF000000u | (colours[c] & 0xFFFFFF);
                    }
                sp.half = seeThrough;
                pic = walk.effectPics.emplace(key, std::move(sp)).first;
            }
            Walk::Sprite sp = pic->second;
            sp.x = e.x; sp.y = e.y;
            // (the owner: the weapons' effects jumping) each effect keyed by its serial, so the frames between two
            // remakings draw it between where it was and is, as the units it flies between are
            sp.key = int64_t(1) << 32 | int64_t(e.serial);
            sp.z = float(land.HeightAt(int(e.x), int(e.y))) + e.lift;
            sp.order = WalkOrderOf(o);
            sp.order.kx = sp.order.rx = e.x; sp.order.ry = e.y; sp.order.rz = sp.z;
            sp.ordered = true;
            walk.sprites.push_back(std::move(sp));
        }
    }

    // (round 548) the battle moved on an update: the units and effects made again, the props kept unless one went
    // The ground's level at each landscape vertex as the battle's view works it out (TerrainView::Render, 0x4A0003):
    // its lit level less the scorch and the moving lights, times the fog's dimming (b under "Fog smooth index": b /
    // index + (1 - that) x "Fog darkness"; only in the 3D Battleview, Walk about being a look), through the terrain's
    // levels table, at least 8. The ground's picture was captured at the levels then; each vertex's now over then is
    // its brightness (x 128), so the ground darkens where the fog is and where shells scorch it after.
    void BattleMap::WalkShade(bool capture)
    {
        const int w = land.Width(), h = land.Height();
        const auto& verts = land.Vertices();
        const auto& scorch = land.Scorched();
        const size_t n = size_t(std::max(0, w)) * size_t(std::max(0, h));
        if (n == 0 || verts.size() < n) { walk.shade.clear(); walk.shadeFrom.clear(); return; }
        auto level = [&](int v) {
            v = std::clamp(v, 0, 255);
            return std::clamp(levels.size() == 256 ? int(levels[size_t(v)]) : v >> 2, 8, 63);
        };
        const bool fogged = walk.battleview && fog.enabled && fog.map.size() == n;
        auto shown = [&](size_t i, bool withFog) {
            double f = 1.0;
            if (withFog)
            {
                const int b = fog.map[i];
                if (b < fog.smooth) { const double q = double(b) / std::max(1, fog.smooth); f = q + (1.0 - q) * fog.darkness; }
            }
            const int s = scorch.size() == n ? int(scorch[i]) : 0;
            return std::clamp(int((int(verts[i].light) - s - int(verts[i].dynamicLight)) * f), 0, 255);
        };
        if (capture || walk.shadeFrom.size() != n)
        {
            walk.shadeFrom.resize(n);
            for (size_t i = 0; i < n; i++) walk.shadeFrom[i] = uint8_t(level(shown(i, false)));   // (captured with the fog and the lights off)
        }
        // (the owner: "No headlights on the terrain") the battle's lights added as the battle's view adds them
        // (TerrainView::AddLight onto each vertex's shown level, the whole map its window), after the fog's dimming
        auto& lit = land.Vertices();
        for (size_t i = 0; i < n; i++) lit[i].shown = uint8_t(shown(i, fogged));
        const TerrainView::Window whole{ 0, 0, w, h };
        for (const Light& l : lights)
            if (l.alive) TerrainView::AddLight(land, whole, l.x, l.y, l.z, l.range, l.intensity);
        // (the owner: "the headlights are not as bright as the original") the shade table isn't a brightness: its
        // higher levels go towards yellow and white, so a vertex's colour now is fitted from the colour captured, each
        // channel a gain and an addition, by least squares over the table's 256 colours at the two levels
        if (walk.shadeFits.size() != 64 * 64) walk.shadeFits.assign(64 * 64, 0);
        auto fit = [&](int from, int to) -> uint64_t {
            uint64_t& got = walk.shadeFits[size_t(from) * 64 + size_t(to)];
            if (got) return got;
            uint32_t gain = 0, add = 0;
            const uint32_t* a = table.Level(from);
            const uint32_t* b = table.Level(to);
            for (int c = 0; c < 3; c++)
            {
                double sx = 0, sy = 0, sxx = 0, sxy = 0;
                for (int t = 1; t < 256; t++)
                {
                    const double x = double((a[t] >> (16 - 8 * c)) & 255), y = double((b[t] >> (16 - 8 * c)) & 255);
                    sx += x; sy += y; sxx += x * x; sxy += x * y;
                }
                const double m = 255.0, var = sxx - sx * sx / m;
                double g = var > 1e-6 ? (sxy - sx * sy / m) / var : 1.0;
                g = std::clamp(g, 0.0, 255.0 / 32.0);
                const double off = std::clamp((sy - g * sx) / m, -256.0, 254.0);
                gain |= uint32_t(std::clamp(int(std::lround(g * 32.0)), 0, 255)) << (8 * c);
                add |= uint32_t(std::clamp(int(std::lround(off / 2.0 + 128.0)), 0, 255)) << (8 * c);
            }
            got = (uint64_t(1) << 63) | (uint64_t(add) << 32) | gain;
            return got;
        };
        walk.shade.resize(n * 2);
        for (size_t i = 0; i < n; i++)
        {
            const int from = std::clamp(int(walk.shadeFrom[i]), 0, 63), to = std::clamp(level(lit[i].shown), 0, 63);
            if (from == to) { walk.shade[i * 2] = r3d::ShadeNone[0]; walk.shade[i * 2 + 1] = r3d::ShadeNone[1]; continue; }
            const uint64_t f = fit(from, to);
            walk.shade[i * 2] = uint32_t(f & 0xFFFFFFu);
            walk.shade[i * 2 + 1] = uint32_t((f >> 32) & 0xFFFFFFu);
        }
        walk.shadeGen++;
        walk.frame.clear();
        if (std::getenv("WOWENGINE_WALK_TIME"))
        {
            size_t darker = 0, lighter = 0;
            size_t burnt = 0; for (uint8_t s : land.Scorched()) burnt += s != 0;
            for (size_t i = 0; i + 1 < walk.shade.size(); i += 2) { const int g = int((walk.shade[i] >> 8) & 255); darker += g < 32; lighter += g > 32; }
            SDL_Log("Walk about: the ground's shade, %zu of %zu vertices darker than captured, %zu lighter (the fog %s, %zu scorched), %zu shadow faces, %zu lights", darker, n, lighter, fogged ? "on" : "off", burnt, walk.shadowFaces.size(), walk.faceLights.size());
        }
    }

    // The units' shadows: each shadow part (the battle's own shadow models, 0x14B-0x14D, posed with its unit and
    // stretched by the sun as the battle draws them, darkening) as faces lying on the ground under their corners,
    // drawn darkening what's there to ShadowDark once (the Shadows group: after the solid things, before the
    // see-through). Units unseen in the fog cast none in the Battleview. *Approximation*: the battle darkens through
    // b16.hsh by the face's level; here one darkness.
    void BattleMap::WalkShadows()
    {
        walk.shadowFaces.clear();
        // each texel's darkness (0-255): b16.hsh's row for it (the texel's low 6 bits) taken on a full green, as the
        // battle's shadow span puts a pixel's channels through it; without the table, 150 where the texel isn't 0
        uint8_t dark[64];
        const std::vector<uint16_t>& blend = ShadowBlend();
        for (int t = 0; t < 64; t++)
        {
            if (blend.size() >= 64 * 256) { const uint16_t c = blend[size_t(t) * 256 + 64 + 63]; dark[t] = uint8_t(((c >> 5) & 63) * 255 / 63); }
            else dark[t] = t ? 150 : 255;
        }
        std::vector<WofInstance::Face> faces;
        std::map<const uint8_t*, const std::vector<uint32_t>*> seen;
        for (const ViewObject& o : objects)
        {
            if (!o.wof || !o.wof->Shadow() || o.unit < 0 || size_t(o.unit) >= units.size()) continue;
            const Unit& u = units[size_t(o.unit)];
            if (!u.started || u.hidden || u.under || (walk.battleview && u.fogged)) continue;
            faces.clear();
            o.wof->Faces(sun, faces, {}, 2.5f, 1.0f, &land);
            const std::array<double, 2> fine = WalkFraction(o.unit);
            const Upright up = WalkUpright(o.unit);     // (upright, as the models are)
            const std::array<double, 3> shift = WalkPartShift(o.unit, o.wof);
            for (const WofInstance::Face& f : faces)
            {
                if (!f.tex || f.texSize < 256) continue;
                // its picture: made once for each atlas's bytes (each unit's shadow has its own copy of them)
                const std::vector<uint32_t>* pic = nullptr;
                if (auto it = seen.find(f.tex); it != seen.end()) pic = it->second;
                else
                {
                    uint64_t h = 1469598103934665603ull ^ f.texSize;
                    for (size_t k = 0; k < f.texSize; k++) h = (h ^ f.tex[k]) * 1099511628211ull;
                    auto& made = walk.shadowPics[h];
                    if (made.empty())
                    {
                        made.resize(f.texSize / 256 * 256);
                        for (size_t k = 0; k < made.size(); k++) made[k] = 0xFF000000u | uint32_t(dark[f.tex[k] & 63]) * 0x010101u;
                    }
                    pic = &made;
                    seen[f.tex] = pic;
                }
                Walk::ShadowFace sf;
                sf.tex = r3d::Texture{ pic->data(), 256, int(pic->size() / 256), true };
                for (int k = 0; k < 3; k++)
                {
                    double px = f.s[k][0] + shift[0], py = f.s[k][1] + shift[1], pz = f.s[k][2] + shift[2];
                    up.Move(px, py, pz);
                    px += fine[0]; py += fine[1];
                    sf.v[k].x = px; sf.v[k].y = py;
                    sf.v[k].z = WalkGround(float(px), float(py));     // (on the ground under it)
                    sf.v[k].u = f.uv[k][0] + 0.5; sf.v[k].v = f.uv[k][1] + 0.5;
                }
                sf.unit = o.unit;
                sf.key = u.id;
                walk.shadowFaces.push_back(sf);
            }
        }
    }

    // (the owner: "can the areas outside the map be black not light blue") the sky, all that is not the ground: black,
    // by day and night alike. (Before, the ambient light's blue and a pale haze, turned towards the land's night
    // colours at night.)
    void BattleMap::WalkSky(uint32_t& top, uint32_t& haze) const
    {
        top = haze = 0xFF000000u;
    }

    r3d::Texture BattleMap::WalkGroundTexture() const
    {
        r3d::Texture t{ walk.ground.data(), walk.texW, walk.texH, true };
        if (!walk.shade.empty() && land.Cell() > 0)
        {
            t.shade = walk.shade.data();
            t.shadeW = land.Width(); t.shadeH = land.Height();
            t.shadeScale = double(Walk::Step) * 65536.0 / double(land.Cell());     // (a texel's world units, in vertices)
        }
        return t;
    }

    // A crossed picture: its picture upright along the world's x and along its y through its point, a pixel a world
    // unit across and HeightPerRow up, its foot row (ay) on the ground
    void BattleMap::Walk::WalkCrossed(const Sprite& sp, r3d::Vertex out[4][3])
    {
        for (int plane = 0; plane < 2; plane++)
        {
            const double ax = plane == 0 ? 1.0 : 0.0, ay = plane == 0 ? 0.0 : 1.0;
            auto corner = [&](double px, double py) {
                r3d::Vertex v;
                // (a row of the picture is HeightPerRow of height, as the battle's view shows height: so from the
                // battle's own angle it's the picture the battle shows)
                const double dx = px - sp.ax, dz = (sp.ay - py) * double(HeightPerRow);
                v.x = sp.x + ax * dx; v.y = sp.y + ay * dx; v.z = sp.z + dz;
                v.u = px; v.v = py;
                return v;
            };
            const r3d::Vertex a = corner(0, 0), b = corner(sp.w, 0), c = corner(sp.w, sp.h), d = corner(0, sp.h);
            out[plane * 2][0] = a; out[plane * 2][1] = b; out[plane * 2][2] = c;
            out[plane * 2 + 1][0] = a; out[plane * 2 + 1][1] = c; out[plane * 2 + 1][2] = d;
        }
    }

    bool BattleMap::WalkGpuWanted() const
    {
        return (setup.walkGpu || setup.effects3D > 0 || std::getenv("WOWENGINE_WALK_GPU")) && !std::getenv("WOWENGINE_WALK_SOFTWARE");
    }

    bool BattleMap::WalkFxReplace() const
    {
        return setup.effects3D == 2 && WalkGpuWanted() && gpu3d::Painter::Get() != nullptr;
    }

    bool BattleMap::WalkLive() const
    {
        if (!setup.walkGpu && setup.effects3D <= 0 && !std::getenv("WOWENGINE_WALK_GPU")) return false;
        const gpu3d::Painter* gpu = gpu3d::Painter::Get();
        return gpu && gpu->Attached();
    }

    void BattleMap::WalkRefresh()
    {
        const uint64_t refreshStarted = SDL_GetTicksNS();
        frametimes::Timer rebuild(frametimes::RebuildUnits);
        walk.since = 0;
        walk.faceLights = FaceLights();
        walk.captureNs = 0;
        // (step 2) where the units and effects are now, for the frames drawn before the next update
        walk.wasSprites.clear();
        walk.wasFaces.clear();
        for (size_t i = walk.staticSprites; i < walk.sprites.size(); i++)
        {
            const Walk::Sprite& sp = walk.sprites[i];
            walk.wasSprites.push_back({ sp.key, { sp.x, sp.y, sp.z } });
        }
        for (size_t i = walk.staticFaces; i < walk.faces.size(); i++)
        {
            const Walk::ModelFace& m = walk.faces[i];
            Walk::Was w;
            w.unit = m.key;
            w.id = m.id;
            for (int k = 0; k < 3; k++) { w.p[k * 3] = float(m.v[k].x); w.p[k * 3 + 1] = float(m.v[k].y); w.p[k * 3 + 2] = float(m.v[k].z); }
            walk.wasFaces.push_back(w);
        }
        walk.wasShadows.clear();
        for (const Walk::ShadowFace& sf : walk.shadowFaces)
        {
            Walk::Was w;
            w.unit = sf.key;
            for (int k = 0; k < 3; k++) { w.p[k * 3] = float(sf.v[k].x); w.p[k * 3 + 1] = float(sf.v[k].y); w.p[k * 3 + 2] = float(sf.v[k].z); }
            walk.wasShadows.push_back(w);
        }
        walk.gpuDynamicGen = NextGpuGen();
        // (the owner: the slowdowns as trees and scenery go) a prop gone takes out only its own pictures and faces;
        // every prop's picture was taken again (each drawn alone) only when one came back or a new one came
        bool remake = props.size() != walk.propAlive.size();
        std::vector<uint8_t> gone;
        int alive = 0;
        for (size_t i = 0; i < props.size(); i++)
        {
            alive += props[i].alive;
            if (remake) continue;
            if (props[i].alive && !walk.propAlive[i]) remake = true;
            else if (!props[i].alive && walk.propAlive[i]) { if (gone.empty()) gone.assign(props.size(), 0); gone[i] = 1; }
        }
        // (MODERN, the map edit panel) while it's open the props it changes are made again by it, only those
        // (MapEditWalkUpdate, WalkPropsAgain): not all of them here, which takes seconds on a big map
        if (mapEdit.on && setup.editor) { remake = false; gone.clear(); }
        if (!remake && !gone.empty())
        {
            auto isGone = [&](int p) { return p >= 0 && size_t(p) < gone.size() && gone[size_t(p)]; };
            const auto sEnd = walk.sprites.begin() + std::ptrdiff_t(walk.staticSprites);
            const auto sCut = std::stable_partition(walk.sprites.begin(), sEnd, [&](const Walk::Sprite& sp) { return !isGone(sp.prop); });
            walk.sprites.erase(sCut, sEnd);
            walk.staticSprites = size_t(sCut - walk.sprites.begin());
            const auto fEnd = walk.faces.begin() + std::ptrdiff_t(walk.staticFaces);
            const auto fCut = std::stable_partition(walk.faces.begin(), fEnd, [&](const Walk::ModelFace& m) { return !isGone(m.prop); });
            walk.faces.erase(fCut, fEnd);
            walk.staticFaces = size_t(fCut - walk.faces.begin());
            for (size_t i = 0; i < gone.size(); i++) if (gone[i]) walk.propAlive[i] = 0;
            walk.propsAlive = alive;
            walk.gpuStaticGen = NextGpuGen();
        }
        if (remake)
        {
            walk.gpuStaticGen = NextGpuGen();
            walk.sprites.clear();
            walk.faces.clear();
            WalkSprites();
        }
        else
        {
            for (auto it = walk.pictures.begin(); it != walk.pictures.end();)
                it = it->first.rfind("unit type ", 0) == 0 ? walk.pictures.erase(it) : std::next(it);
            walk.sprites.resize(walk.staticSprites);
            walk.faces.resize(walk.staticFaces);
            std::vector<uint32_t> full, bare;
            WalkUnits(full, bare);
        }
        const uint64_t unitsMade = SDL_GetTicksNS();
        rebuild.Next(frametimes::RebuildRest);
        WalkEffects();
        WalkShadows();
        WalkShade(false);
        walk.frame.clear();
        {
            // (step 2) how often the remaking can be: its time, averaged, kept to an eighth of each second
            const double ms = double(SDL_GetTicksNS() - refreshStarted) / 1e6;
            walk.cost = walk.cost <= 0 ? ms : walk.cost * 0.8 + ms * 0.2;
            // (made rarer at once, but oftener only when clearly there's room: a time on the boundary would otherwise
            // turn it back and forth, and the units' pace between two remakings with it, seen as a pulsing)
            int every = std::clamp(int(std::ceil(walk.cost * 30.0 / 125.0)), 1, 8);
            if (every < walk.every) every = std::min(walk.every, std::clamp(int(std::ceil(walk.cost * 1.25 * 30.0 / 125.0)), 1, 8));
            if (every != walk.every && WalkLive())
            {
                SDL_Log("Walk about GPU: the units made again every %d updates (%.1f ms each), the frames between drawn between", every, walk.cost);
                walk.every = every;
            }
        }
        if (std::getenv("WOWENGINE_WALK_TIME"))
        {
            size_t pictures = 0;
            for (const auto& [name, n] : walk.pictures) if (name.rfind("unit type ", 0) == 0) pictures += size_t(n);
            SDL_Log("Walk about: the running battle's scene made again in %.1f ms (the units %.1f ms, %zu of them pictures taken in %.1f ms; the effects %.1f ms)",
                    double(SDL_GetTicksNS() - refreshStarted) / 1e6, double(unitsMade - refreshStarted) / 1e6, pictures, double(walk.captureNs) / 1e6, double(SDL_GetTicksNS() - unitsMade) / 1e6);
        }
        if (walk.battleview && std::getenv("WOWENGINE_WALK_TIME"))
        {
            int hidden = 0, other = 0;
            for (const Unit& u : units) if (u.started && !u.hidden && !Mine(u)) { other++; hidden += u.fogged; }
            SDL_Log("Walk about: 3D Battleview, %d of the other side's %d units unseen in the fog, not drawn", hidden, other);
        }
    }

    void BattleMap::WalkRun(bool on)
    {
        if (walk.running == on) return;
        walk.running = on;
        if (on) WalkRefresh();
        SDL_Log(on ? "Walk about: the battle runs (P to pause it)" : "Walk about: the battle paused (P to run it)");
    }

    // (round 548, V034-PLAN.md 4.2) the level viewer's checklist: what the 3D view still draws as a picture tinted
    // red, the buildings' made-up backs blue (mirrored) and purple (walls), the texture pack's models green; the list of
    // what's a picture, by name, in WoWEngine.log
    void BattleMap::WalkMissing()
    {
        walk.missing = !walk.missing;
        walk.frame.clear();
        if (!walk.missing) { SDL_Log("Walk about: what's missing no longer shown"); return; }
        int sprites = 0, pack = 0, own = 0;
        for (const Walk::Sprite& sp : walk.sprites) sprites += !sp.half;
        for (const Walk::ModelFace& m : walk.faces) { own += m.kind == 0; pack += m.kind == 3; }
        SDL_Log("Walk about, what's missing (L): %d standing pictures (red), %d model faces, %d faces from the texture "
                "pack (green)", sprites, own, pack);
        for (const auto& [name, n] : walk.pictures) SDL_Log("  a picture: %s x %d", name.c_str(), n);
    }

    void BattleMap::WalkWatching(bool on)
    {
        walk.watching = on && walk.orbit;
        if (walk.watching) WalkRun(true);
        SDL_Log(walk.watching ? "Walk about: watching, the view following the fighting (C to stop, Home back)" : "Walk about: watching stopped");
    }

    bool BattleMap::WalkPick(int px, int py, double& wx, double& wy, int* unit, bool groundOnly) const
    {
        if (unit) *unit = -1;
        const int W = walk.lastW, H = walk.lastH;
        if (W <= 0 || H <= 0 || walk.texW <= 0) return false;
        // (round 550) the camera as it is now (riding, it moves with the unit between frames drawn)
        const r3d::Camera cam = PoseCamera(ViewPose(W, H), W);
        // a unit under the mouse: the one whose drawn body the mouse is nearest the middle of (a vehicle before a
        // building, whose box is large)
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        double best = 1e300;
        for (size_t i = 0; i < units.size() && !groundOnly; i++)
        {
            const Unit& un = units[i];
            if (!un.started || un.hidden || un.under || int(i) == walk.ride) continue;
            if (walk.battleview && un.fogged) continue;
            double cx, cy, hw, hh;
            if (!WalkUnitRect(un, cam, W, H, cx, cy, hw, hh)) continue;
            const double off = std::max(std::abs(px - cx) / hw, std::abs(py - cy) / hh);
            const double score = off + (un.vehicle ? 0.0 : 1.0);
            if (off <= 1.0 && score < best) { best = score; wx = un.x; wy = un.y; if (unit) *unit = int(i); }
        }
        if (best < 1e300) return true;
        // else along the ray from the eye through the pixel to the ground
        const double focal = Focal(cam.fov, W);
        const double ax = (px + 0.5 - W * 0.5) / focal, ay = -(py + 0.5 - H * 0.5) / focal;
        double dir[3] = { f[0] + r[0] * ax + u[0] * ay, f[1] + r[1] * ax + u[1] * ay, f[2] + r[2] * ax + u[2] * ay };
        const double len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (double& c : dir) c /= len;
        const double maxX = walk.texW * Walk::Step - 1, maxY = walk.texH * Walk::Step - 1;
        // (the owner: "bridges ... stopping vehicles from traveling over rivers") a bridge's deck stops the ray as the
        // ground does: its top as OnBridge works it out (the ends' heights along it, the ground where that's higher,
        // + 8, ramped over the end segments), over a band either side of its line; the point given is on the line
        // under it, where the bridge's route nodes are, so an order there is an order onto the bridge (the ray went
        // on to the river bed, as much as the deck's height past it, and the vehicles stopped at the bank)
        constexpr double DeckHalf = 28.0;
        auto deck = [&](double x, double y, double z, double& onX, double& onY) {
            for (const BridgeLink& b : bridgeLinks)
            {
                if (b.gone || b.length <= 0) continue;
                const double lx = double(b.bx - b.ax), ly = double(b.by - b.ay), len = std::hypot(lx, ly);
                if (len < 1) continue;
                const double along = ((x - b.ax) * lx + (y - b.ay) * ly) / len;
                if (along < 0 || along > len) continue;
                const double across = std::abs((x - b.ax) * ly - (y - b.ay) * lx) / len;
                if (across > DeckHalf) continue;
                const double px = b.ax + lx / len * along, py = b.ay + ly / len * along;
                const double hA = land.HeightAt(b.ax, b.ay), hB = land.HeightAt(b.bx, b.by);
                const double ground = land.HeightAt(int(px), int(py));
                double top = std::max((hB - hA) * along / len + hA, ground) + 8.0;
                if (along < b.segment) top = (top - ground) * along / b.segment + ground;
                else if (len - b.segment < along) top = (top - ground) * (len - along) / b.segment + ground;
                if (z <= top && z >= top - 24.0) { onX = px; onY = py; return true; }
            }
            return false;
        };
        double prev = 0;
        for (double t = 4; t < 20000; t += 6)
        {
            const double x = cam.x + dir[0] * t, y = cam.y + dir[1] * t, z = cam.z + dir[2] * t;
            if (x < 0 || y < 0 || x > maxX || y > maxY) { if (dir[2] >= 0) break; prev = t; continue; }
            if (double onX = 0, onY = 0; deck(x, y, z, onX, onY))
            {
                wx = std::clamp(onX, 0.0, maxX);
                wy = std::clamp(onY, 0.0, maxY);
                return true;
            }
            if (z <= land.HeightAt(int(x), int(y)))
            {
                // (the crossing found between the last two steps)
                double lo = prev, hi = t;
                for (int k = 0; k < 8; k++)
                {
                    const double m = (lo + hi) * 0.5;
                    const double mx = cam.x + dir[0] * m, my = cam.y + dir[1] * m, mz = cam.z + dir[2] * m;
                    (mz <= land.HeightAt(int(std::clamp(mx, 0.0, maxX)), int(std::clamp(my, 0.0, maxY))) ? hi : lo) = m;
                }
                wx = std::clamp(cam.x + dir[0] * hi, 0.0, maxX);
                wy = std::clamp(cam.y + dir[1] * hi, 0.0, maxY);
                return true;
            }
            prev = t;
        }
        return false;
    }

    // (MODERN, the map edit panel in the 3D view) what's under the mouse: a vehicle as WalkPick finds it; else the
    // building or piece of scenery whose middle (its point, half its size up) is nearest the mouse within its size on
    // the screen; else the one whose ground the mouse's ray meets, as the battle's view's Ctrl drag finds them
    bool BattleMap::WalkPickObject(int px, int py, int& prop, int& unitId) const
    {
        prop = unitId = -1;
        const int W = walk.lastW, H = walk.lastH;
        if (W <= 0 || H <= 0 || walk.texW <= 0) return false;
        double wx = 0, wy = 0;
        int unit = -1;
        const bool ground = WalkPick(px, py, wx, wy, &unit);
        if (unit >= 0 && size_t(unit) < units.size() && units[size_t(unit)].vehicle && units[size_t(unit)].health > 0)
        {
            unitId = units[size_t(unit)].id;
            return true;
        }
        const r3d::Camera cam = PoseCamera(ViewPose(W, H), W);
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        auto building = [&](const Unit& b) { return !b.vehicle && IsBuilding(b) && !IsFence(b.type) && b.fenceOf < 0 && b.health > 0; };
        // what's drawn nearest along the ray from the eye through the pixel: the models' faces, and the crossed
        // pictures' (scenery's) quads where their pixel isn't clear (a tree's empty corners let the click through)
        {
            const double focal = Focal(cam.fov, W);
            const double sx = (px + 0.5 - W * 0.5) / focal, sy = -(py + 0.5 - H * 0.5) / focal;
            const double dir[3] = { f[0] + r[0] * sx + u[0] * sy, f[1] + r[1] * sx + u[1] * sy, f[2] + r[2] * sx + u[2] * sy };
            const double eye[3] = { cam.x, cam.y, cam.z };
            // Moller-Trumbore: the distance along the ray (in dir's lengths) and the hit's weights for b and c
            auto hit = [&](const r3d::Vertex& a, const r3d::Vertex& b, const r3d::Vertex& c, double& t, double& wb, double& wc) {
                const double e1[3] = { b.x - a.x, b.y - a.y, b.z - a.z }, e2[3] = { c.x - a.x, c.y - a.y, c.z - a.z };
                const double p[3] = { dir[1] * e2[2] - dir[2] * e2[1], dir[2] * e2[0] - dir[0] * e2[2], dir[0] * e2[1] - dir[1] * e2[0] };
                const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
                if (std::abs(det) < 1e-9) return false;
                const double inv = 1.0 / det, s[3] = { eye[0] - a.x, eye[1] - a.y, eye[2] - a.z };
                wb = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
                if (wb < 0 || wb > 1) return false;
                const double q[3] = { s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0] };
                wc = (dir[0] * q[0] + dir[1] * q[1] + dir[2] * q[2]) * inv;
                if (wc < 0 || wb + wc > 1) return false;
                t = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
                return t > 0;
            };
            // (not past the ground the ray meets: a thing behind a hill isn't what's clicked)
            double nearest = 1e300;
            if (ground)
            {
                const double dx = wx - cam.x, dy = wy - cam.y, dz = WalkGround(float(wx), float(wy)) - cam.z;
                nearest = std::sqrt((dx * dx + dy * dy + dz * dz) / (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2])) + 4.0;
            }
            int hitProp = -1, hitUnit = -1;
            auto take = [&](int p, int un) {
                if (p >= 0) return size_t(p) < props.size() && props[size_t(p)].alive;
                return un >= 0 && size_t(un) < units.size() && (building(units[size_t(un)]) || (units[size_t(un)].vehicle && units[size_t(un)].health > 0));
            };
            for (const Walk::ModelFace& m : walk.faces)
            {
                double t, wb, wc;
                if ((m.prop < 0 && m.unit < 0) || !hit(m.v[0], m.v[1], m.v[2], t, wb, wc) || t >= nearest || !take(m.prop, m.unit)) continue;
                nearest = t; hitProp = m.prop; hitUnit = m.prop >= 0 ? -1 : m.unit;
            }
            for (const Walk::Sprite& sp : walk.sprites)
            {
                if ((sp.prop < 0 && sp.unit < 0) || sp.px.empty() || sp.half || !WalkShows(sp.unit)) continue;
                // (crossed: its two upright quads; else upright facing the camera, as PaintWalk's standing() draws it,
                // pulled toward the camera as that is, by what of it hangs below its point)
                r3d::Vertex tri[4][3];
                int tris = 4;
                double bias = Walk::CrossedBias;
                if (sp.crossed) Walk::WalkCrossed(sp, tri);
                else
                {
                    auto corner = [&](double cx, double cy) {
                        const double dx = cx - sp.ax, dy = sp.ay - cy;
                        r3d::Vertex v;
                        v.x = sp.x + r[0] * dx + u[0] * dy; v.y = sp.y + r[1] * dx + u[1] * dy; v.z = sp.z + r[2] * dx + u[2] * dy;
                        v.u = cx; v.v = cy;
                        return v;
                    };
                    const r3d::Vertex a = corner(0, 0), b = corner(sp.w, 0), c = corner(sp.w, sp.h), d = corner(0, sp.h);
                    tri[0][0] = a; tri[0][1] = b; tri[0][2] = c;
                    tri[1][0] = a; tri[1][1] = c; tri[1][2] = d;
                    tris = 2;
                    bias = 24.0 + double(sp.h - sp.ay);
                }
                for (int k = 0; k < tris; k++)
                {
                    const r3d::Vertex* t3 = tri[k];
                    double t, wb, wc;
                    if (!hit(t3[0], t3[1], t3[2], t, wb, wc)) continue;
                    t -= bias / std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    if (t >= nearest) continue;
                    const double wa = 1 - wb - wc;
                    const int tu = int(t3[0].u * wa + t3[1].u * wb + t3[2].u * wc), tv = int(t3[0].v * wa + t3[1].v * wb + t3[2].v * wc);
                    if (tu < 0 || tv < 0 || tu >= sp.w || tv >= sp.h || (sp.px[size_t(tv) * size_t(sp.w) + size_t(tu)] >> 24) == 0) continue;
                    if (!take(sp.prop, sp.unit)) continue;
                    nearest = t; hitProp = sp.prop; hitUnit = sp.prop >= 0 ? -1 : sp.unit;
                }
            }
            if (hitProp >= 0) { prop = hitProp; return true; }
            if (hitUnit >= 0) { unitId = units[size_t(hitUnit)].id; return true; }
        }
        if (!ground) return false;
        double near = 1e18;
        for (const Unit& b : units)
        {
            if (!building(b)) continue;
            const double rr = std::max(16, Radius46(b.type)), dx = b.x - wx, dy = b.y - wy, d = dx * dx + dy * dy;
            if (d <= rr * rr && d < near) { near = d; unitId = b.id; }
        }
        if (unitId >= 0) return true;
        for (size_t i = 0; i < props.size(); i++)
        {
            if (!props[i].alive) continue;
            const double rr = std::max(16, Radius46(props[i].type)), dx = props[i].x - wx, dy = props[i].y - wy, d = dx * dx + dy * dy;
            if (d <= rr * rr && d < near) { near = d; prop = int(i); }
        }
        return prop >= 0;
    }

    // (MODERN, the map edit panel) the selection's ring on the ground, the place a drag sets it down, and the brush,
    // drawn in the 3D view as DrawMapEditLand draws them in the battle's
    void BattleMap::DrawMapEditWalk(Canvas& canvas) const
    {
        if (!mapEdit.on || !setup.editor || !walk.running || walk.ride >= 0 || walk.glideLeft > 0) return;
        const int W = canvas.Width(), H = canvas.Height();
        if (W <= 0 || H <= 0 || walk.texW <= 0) return;
        const r3d::Camera cam = PoseCamera(ViewPose(W, H), W);
        uint32_t* out = canvas.Pixels();
        auto put = [&](int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < W && y < H) out[size_t(y) * size_t(W) + size_t(x)] = c | 0xFF000000u; };
        auto ring = [&](double cx, double cy, double rad, uint32_t c) {
            const int n = std::clamp(int(rad * 0.6), 48, 256);
            for (int k = 0; k < n; k++)
            {
                const double a = k * 2 * Pi / n;
                const double x = cx + rad * std::cos(a), y = cy + rad * std::sin(a);
                double sx, sy, d;
                if (!cam.Project(x, y, double(WalkGround(float(x), float(y))) + 1.5, W, H, sx, sy, d)) continue;
                const int ix = int(std::lround(sx)), iy = int(std::lround(sy));
                put(ix, iy, c); put(ix + 1, iy, c); put(ix, iy + 1, c);
            }
        };
        const bool held = mapEdit.down && mapEdit.moved && mouseX >= 0;
        const int mwx = mapEdit.walkPoint ? mapEdit.walkX : mouseX + scrollX;
        const int mwy = mapEdit.walkPoint ? mapEdit.walkY : mouseX >= 0 ? land.ScreenYToWorldY(mwx, mouseY + scrollY) : 0;
        if (mapEdit.tab == MeSelect)
        {
            float x = 0, y = 0;
            int size = 0;
            bool have = false;
            if (mapEdit.selProp >= 0 && size_t(mapEdit.selProp) < props.size() && props[size_t(mapEdit.selProp)].alive)
            {
                const Prop& p = props[size_t(mapEdit.selProp)];
                x = held ? mapEdit.wasX : p.x; y = held ? mapEdit.wasY : p.y; size = Radius46(p.type); have = true;
            }
            for (const Unit& u : units)
                if (mapEdit.selUnit >= 0 && u.id == mapEdit.selUnit && u.health > 0) { x = u.x; y = u.y; size = Radius46(u.type); have = true; break; }
            if (!have) return;
            ring(x, y, std::max(20, size), 0xFFE060u);
            // (the 3D view's made again when it's let go: where it goes shown meanwhile)
            if (held) ring(float(mwx) + mapEdit.grabX, float(mwy) + mapEdit.grabY, std::max(20, size), 0x60FF60u);
            return;
        }
        if ((mapEdit.tab == MeHeight || mapEdit.tab == MePaint) && mouseX >= 0 && mouseY >= 0 && !tool)
        {
            const int cell = std::max(1, land.Cell() >> 16);
            const int rad = mapEdit.tab == MePaint && mapEdit.paintTool == 0 ? mapEdit.radius * 8 : mapEdit.radius * cell;
            ring(mwx, mwy, rad, mapEdit.picking ? 0x60C0FFu : 0xFFFFFFu);
        }
    }

    // (MODERN, the map edit panel) the props edited made again in the 3D view, the rest kept: their pictures and faces
    // taken out of the kept (static) part and made again from each prop as it now is (the whole lot, WalkSprites,
    // takes seconds on a big map); then the units, as each refresh makes them
    void BattleMap::WalkPropsAgain(const std::vector<uint8_t>& redo)
    {
        if (!walk.on || setup.walkDrawing < 1) return;
        const uint64_t started = SDL_GetTicksNS();
        auto again = [&](int p) { return p >= 0 && size_t(p) < redo.size() && redo[size_t(p)]; };
        walk.sprites.resize(walk.staticSprites);
        walk.faces.resize(walk.staticFaces);
        walk.sprites.erase(std::remove_if(walk.sprites.begin(), walk.sprites.end(), [&](const Walk::Sprite& sp) { return again(sp.prop); }), walk.sprites.end());
        walk.faces.erase(std::remove_if(walk.faces.begin(), walk.faces.end(), [&](const Walk::ModelFace& m) { return again(m.prop); }), walk.faces.end());
        std::vector<uint32_t> full, bare;
        WalkProps(full, bare, &redo);
        walk.staticSprites = walk.sprites.size();
        walk.staticFaces = walk.faces.size();
        walk.propsAlive = 0;
        walk.propAlive.assign(props.size(), 0);
        for (size_t i = 0; i < props.size(); i++) { walk.propsAlive += props[i].alive; walk.propAlive[i] = props[i].alive; }
        walk.gpuStaticGen = NextGpuGen();
        WalkRefresh();          // (the units and effects, and the shadows, made again over them)
        walk.frame.clear();
        int n = 0;
        for (uint8_t r : redo) n += r;
        SDL_Log("Map edit: %d of the scenery made again in the 3D view (%.0f ms)", n, double(SDL_GetTicksNS() - started) / 1e6);
    }

    // (MODERN, the map edit panel) the ground's heights and picture taken again over a rectangle of the world, as
    // WalkCapture takes them over the whole of it: the battle's view of the bare ground drawn (a view at a time) over
    // the part of the picture that rectangle shows in, each texel's colour where its point shows there
    void BattleMap::WalkGroundRegion(int x0, int y0, int x1, int y1)
    {
        if (!walk.on || walk.texW <= 0 || walk.texH <= 0) return;
        const uint64_t started = SDL_GetTicksNS();
        const int step = Walk::Step, pw = land.WorldWidth(), ph = land.WorldHeight();
        const int i0 = std::clamp(x0 / step, 0, walk.texW - 1), i1 = std::clamp(x1 / step, 0, walk.texW - 1);
        const int j0 = std::clamp(y0 / step, 0, walk.texH - 1), j1 = std::clamp(y1 / step, 0, walk.texH - 1);
        int top = ph, foot = -1;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++)
            {
                const int wx = i * step, wy = j * step, h = land.HeightAt(wx, wy);
                walk.height[size_t(j) * size_t(walk.texW) + size_t(i)] = int16_t(std::clamp(h, -32000, 32000));
                const int sy = land.ProjectY(wy, h);
                top = std::min(top, sy);
                foot = std::max(foot, sy);
            }
        const int rx0 = i0 * step, rx1 = std::min(pw - 1, i1 * step), ry0 = std::max(0, top), ry1 = std::min(ph - 1, foot);
        if (rx1 >= rx0 && ry1 >= ry0)
        {
            const int rw = rx1 - rx0 + 1, rh = ry1 - ry0 + 1;
            std::vector<uint32_t> bare(size_t(rw) * size_t(rh), 0);
            const int keepX = scrollX, keepY = scrollY;
            std::vector<std::pair<float, int>> gunLook;     // (drawing steps the guns' look: kept, as WalkCapture keeps it)
            for (const Unit& u : units) for (const Gun& g : u.guns) gunLook.push_back({ g.beamPhase, g.flashFrame });
            const bool keepFog = fog.enabled;
            fog.enabled = false;
            capturing = captureGroundOnly = true;
            const int tw = std::max(64, viewW), th = std::max(64, viewH);
            std::vector<uint32_t> tile(size_t(tw) * size_t(th));
            for (int y = ry0; y <= ry1; y += th)
                for (int x = rx0; x <= rx1; x += tw)
                {
                    scrollX = x; scrollY = y;
                    Canvas c(tile.data(), tw, th, res);
                    DrawLand(c);
                    for (int j = 0; j < th && y + j <= ry1; j++)
                        std::copy_n(&tile[size_t(j) * size_t(tw)], std::min(tw, rx1 - x + 1), &bare[size_t(y + j - ry0) * size_t(rw) + size_t(x - rx0)]);
                }
            capturing = captureGroundOnly = false;
            fog.enabled = keepFog;
            scrollX = keepX; scrollY = keepY;
            size_t k = 0;
            for (const Unit& u : units) for (const Gun& g : u.guns) if (k < gunLook.size()) { g.beamPhase = gunLook[k].first; g.flashFrame = gunLook[k].second; k++; }
            for (int j = j0; j <= j1; j++)
                for (int i = i0; i <= i1; i++)
                {
                    const int wx = i * step, wy = j * step;
                    const int sy = land.ProjectY(wy, walk.height[size_t(j) * size_t(walk.texW) + size_t(i)]);
                    if (sy >= ry0 && sy <= ry1 && wx >= rx0 && wx <= rx1)
                        walk.ground[size_t(j) * size_t(walk.texW) + size_t(i)] = bare[size_t(sy - ry0) * size_t(rw) + size_t(wx - rx0)] | 0xFF000000u;
                }
        }
        WalkShade(true);        // (the lights' shading fitted again to the ground as it's now captured)
        walk.gpuStaticGen = NextGpuGen();
        walk.frame.clear();
        SDL_Log("Map edit: the 3D view's ground made again over %d x %d (%.0f ms)", x1 - x0, y1 - y0, double(SDL_GetTicksNS() - started) / 1e6);
    }

    bool BattleMap::WalkBoxButton(int px, int py, bool down, std::optional<Command>& out)
    {
        if (walk.boxReplay) return false;                   // (the held press going on as a click)
        if (down)
        {
            // only a plain press on the field: nothing else has the mouse (the panels and the popup came first)
            if (tool || holo || !popup.empty() || infoPage || endBox || Dragging() || swallowLeftUp) return false;
            if (setup.editor && (SDL_GetModState() & SDL_KMOD_CTRL)) return false;
            walk.boxDown = true; walk.boxing = false;
            walk.box0x = walk.box1x = px; walk.box0y = walk.box1y = py;
            return true;
        }
        if (!walk.boxDown) return false;
        walk.boxDown = false;
        if (walk.boxing)
        {
            // the battle's own box (ReleaseLeft), each unit where the 3D view shows it
            walk.boxing = false;
            dragX0 = walk.box0x; dragY0 = walk.box0y; dragX1 = px; dragY1 = py;
            boxActive = true; boxIn3D = true;
            ReleaseLeft(px, py);
            boxActive = boxIn3D = false;
            return true;
        }
        // a click: the press held back, then this release
        walk.boxReplay = true;
        std::optional<Command> pressed = OnMouseButton(walk.box0x, walk.box0y, true);
        out = OnMouseButton(px, py, false);
        walk.boxReplay = false;
        if (!out) out = pressed;
        return true;
    }

    bool BattleMap::WalkBoxMove(int px, int py)
    {
        if (!walk.boxDown) return false;
        walk.box1x = px; walk.box1y = py;
        if (!walk.boxing && (std::abs(px - walk.box0x) > 4 || std::abs(py - walk.box0y) > 4)) walk.boxing = true;
        return walk.boxing;
    }

    bool BattleMap::WalkUnitScreen(const Unit& u, int& sx, int& sy) const
    {
        const int W = walk.lastW, H = walk.lastH;
        if (W <= 0 || H <= 0) return false;
        const r3d::Camera cam = PoseCamera(ViewPose(W, H), W);
        double x, y, hw, hh;
        if (!WalkUnitRect(u, cam, W, H, x, y, hw, hh)) return false;
        sx = int(std::lround(x)); sy = int(std::lround(y));
        return true;
    }

    bool BattleMap::WalkUnitRect(const Unit& u, const r3d::Camera& cam, int W, int H, double& cx, double& cy, double& hw, double& hh) const
    {
        if (walk.bodiesGen != walk.gpuDynamicGen)
        {
            walk.bodiesGen = walk.gpuDynamicGen;
            walk.bodies.clear();
            auto add = [&](int64_t key, double x, double y, double z) {
                const float p[3] = { float(x), float(y), float(z) };
                auto [it, fresh] = walk.bodies.try_emplace(key, Walk::Body{ { p[0], p[1], p[2] }, { p[0], p[1], p[2] } });
                if (!fresh)
                    for (int k = 0; k < 3; k++) { it->second.lo[k] = std::min(it->second.lo[k], p[k]); it->second.hi[k] = std::max(it->second.hi[k], p[k]); }
            };
            // (the units' are after the props'; a gun's beam, id 0x70000000 up, reaches to its target: not its body)
            for (size_t i = walk.staticFaces; i < walk.faces.size(); i++)
            {
                const Walk::ModelFace& m = walk.faces[i];
                if (m.unit < 0 || m.key < 0 || m.id >= 0x70000000) continue;
                for (const r3d::Vertex& v : m.v) add(m.key, v.x, v.y, v.z);
            }
            // a unit drawn as a picture: what of it isn't clear
            for (size_t i = walk.staticSprites; i < walk.sprites.size(); i++)
            {
                const Walk::Sprite& sp = walk.sprites[i];
                if (sp.unit < 0 || sp.key < 0 || sp.half || sp.px.size() < size_t(sp.w) * size_t(sp.h)) continue;
                int l = sp.w, t = sp.h, r = -1, b = -1;
                for (int y = 0; y < sp.h; y++)
                    for (int x = 0; x < sp.w; x++)
                        if (sp.px[size_t(y) * size_t(sp.w) + size_t(x)] >> 24) { l = std::min(l, x); r = std::max(r, x); t = std::min(t, y); b = std::max(b, y); }
                if (r < 0) continue;
                const double half = std::max(1.0, (r - l + 1) * 0.5), mid = (l + r + 1) * 0.5 - sp.ax;
                // (it faces the camera: as wide every way round)
                const double reach = std::abs(mid) + half;
                add(sp.key, sp.x - reach, sp.y - reach, double(sp.z) + sp.ay - (b + 1));
                add(sp.key, sp.x + reach, sp.y + reach, double(sp.z) + sp.ay - t);
            }
        }
        // (nothing drawn of it: a square over its point, as before)
        const double size = std::max(12, Selectable(u));
        const double ground = land.HeightAt(int(u.x), int(u.y));
        double lo[3] = { u.x - size * 0.5, u.y - size * 0.5, ground }, hi[3] = { u.x + size * 0.5, u.y + size * 0.5, ground + size };
        if (auto it = walk.bodies.find(u.id); it != walk.bodies.end())
            for (int k = 0; k < 3; k++) { lo[k] = it->second.lo[k]; hi[k] = it->second.hi[k]; }
        double d;
        if (!cam.Project((lo[0] + hi[0]) * 0.5, (lo[1] + hi[1]) * 0.5, (lo[2] + hi[2]) * 0.5, W, H, cx, cy, d)) return false;
        double x0 = cx, x1 = cx, y0 = cy, y1 = cy;
        for (int c = 0; c < 8; c++)
        {
            double sx, sy;
            if (!cam.Project(c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2], W, H, sx, sy, d)) continue;
            x0 = std::min(x0, sx); x1 = std::max(x1, sx); y0 = std::min(y0, sy); y1 = std::max(y1, sy);
        }
        cx = (x0 + x1) * 0.5; cy = (y0 + y1) * 0.5;
        // (never smaller than can be hit, nor than the brackets' corners need)
        hw = std::max(10.0, (x1 - x0) * 0.5);
        hh = std::max(10.0, (y1 - y0) * 0.5);
        return true;
    }

    bool BattleMap::WalkMouse(int& px, int& py, bool press, bool groundOnly)
    {
        double wx = 0, wy = 0;
        int unit = -1;
        if (!WalkPick(px, py, wx, wy, &unit, groundOnly)) return false;
        // (MODERN, the owner: "bridges ... stopping vehicles from traveling over rivers") a point on a bridge's span
        // is its end nearer the point: the battle sends a move to the nearest vertex the group can stand on
        // (NearestPassable), which from over the river is somewhere along a bank, not over the bridge; past the
        // middle it's the far end, so the group crosses
        if (unit < 0 && !groundOnly)
            for (const BridgeLink& b : bridgeLinks)
            {
                if (b.gone || b.length <= 0) continue;
                const double lx = double(b.bx - b.ax), ly = double(b.by - b.ay), len = std::hypot(lx, ly);
                if (len < 1) continue;
                const double along = ((wx - b.ax) * lx + (wy - b.ay) * ly) / len;
                const double across = std::abs((wx - b.ax) * ly - (wy - b.ay) * lx) / len;
                if (across > 32.0 || along < b.segment || along > len - b.segment) continue;
                if (along < len * 0.5) { wx = b.ax; wy = b.ay; } else { wx = b.bx; wy = b.by; }
                break;
            }
        const int sy = land.ProjectY(int(wy), land.HeightAt(int(wx), int(wy)));
        if (press) ScrollTo(int(wx) - viewW / 2, sy - viewH / 2);
        int vx = int(wx) - scrollX, vy = sy - scrollY;
        // (the owner: the hover) a unit under the mouse: the battle's view's point for it is its hotspot's middle
        // (UnitScreen, raised as its picture is), not its foot, so the battle's view finds it there too
        if (unit >= 0 && size_t(unit) < units.size()) UnitScreen(units[size_t(unit)], vx, vy);
        px = int(int64_t(vx) * picW / std::max(1, viewW));
        py = int(int64_t(vy) * picH / std::max(1, viewH));
        return true;
    }

    // (round 548) the player's selected units marked in the 3D view as the battle marks them: the four corners round
    // each (sized as it's seen there) and its health bar under them
    void BattleMap::DrawWalkMarks(Canvas& canvas) const
    {
        const int W = canvas.Width(), H = canvas.Height();
        DrawMapEditWalk(canvas);        // (MODERN: the map edit panel's selection and brush)
        // the left button's box being dragged (WalkBoxButton), as the battle draws its own
        if (walk.boxing && walk.running)
            DrawDragBox(canvas, std::min(walk.box0x, walk.box1x), std::min(walk.box0y, walk.box1y),
                        std::max(walk.box0x, walk.box1x), std::max(walk.box0y, walk.box1y));
        // (round 549, 4.6) riding a Martian machine: the Martian HUD's frame round the view (HUD-UL ... BR.spr,
        // graphics 0x62-0x67: in the game's files, drawn by nothing in the PC game; docs/ARTWORK.md), and the ridden
        // unit's health under the sight
        if (walk.ride >= 0 && size_t(walk.ride) < units.size() && walk.glideLeft == 0)
        {
            const Unit& me = units[size_t(walk.ride)];
            const bool martian = Own(me.players) ? !setup.human : setup.human;
            if (martian)
            {
                // (round 549, the owner: "the corners are different as are the two mid way part ones, almost as if
                // the first person hud could have multiple arrangements") the corners are two pairs: the long sweeps
                // (UL 0x62, BR 0x67) and the hooks (UR 0x64, BL 0x65); H goes through the arrangements
                // (round 549, the owner, after: "you should use the same corner piece as all four corners for four
                // possible main variants as they are all unique so they mirror to some extent but there are more
                // possible variants such as rotation") 0 each piece where its name puts it; 1-4 one corner piece
                // (UL, UR, BL, BR) mirrored into all four corners; 5-8 the same turned a quarter (its long side down
                // the screen's side)
                enum { UL = 0x62, UM = 0x63, UR = 0x64, BL = 0x65, BM = 0x66, BR = 0x67 };
                static constexpr int corner[4] = { UL, UR, BL, BR };
                const int layout = walk.hudLayout;
                for (int c = 0; c < 4; c++)
                {
                    const int g = layout == 0 ? corner[c] : corner[(layout - 1) % 4];
                    DrawHudPiece(canvas, g, c & 1, c >> 1, layout >= 5, 1, W / 2, H / 2);
                }
                DrawHudPiece(canvas, UM, 2, 0, false, 1, W / 2, 0);
                DrawHudPiece(canvas, BM, 2, 1, false, 1, W / 2, H);
                // (the owner: "duplicate the ones in the middle of the screen as cursors at the centre by doubling
                // them", then: "you also have the reticle ones the wrong way around") the sight: the bottom middle
                // piece above the middle, the top one below it, at their size or doubled
                if (walk.hudSight > 0)
                {
                    const int k = walk.hudSight;
                    DrawHudPiece(canvas, BM, 2, 1, false, k, W / 2, H / 2 - 2);
                    DrawHudPiece(canvas, UM, 2, 0, false, k, W / 2, H / 2 + 2);
                }
            }
            if (const Sprite* bar = res.GetSprite(7))
            {
                const int frames = bar->FrameCount();
                const int max = MaxHealth(me.type, me.players);
                const float damage = 1.0f - (max > 0 ? float(me.health) / float(max) : 1.0f);
                canvas.DrawSprite(7, std::clamp(int(float(frames) * damage), 0, std::max(0, frames - 1)), W / 2, H - 72);
            }
            // (round 587) the seat as tuned (Ctrl with the riding keys), for a few seconds: what RideCameras.ini now holds
            if (SDL_GetTicks() < walk.tuneUntil)
                if (const Font* font = res.GetFont(0x72))
                {
                    const ridecam::Seat& s = walk.seat;
                    char line[256];
                    if (walk.rideThird)
                        std::snprintf(line, sizeof line, "%s 0x%X: behind %g, above %g%s", RideTypeName(me.type).c_str(), unsigned(me.type),
                                      std::round(double(walk.rideBack)), s.above, setup.rideCamerasOwn ? "  (RideCameras.ini)" : "  (a mod's: not kept)");
                    else
                        std::snprintf(line, sizeof line, "%s 0x%X: height %s (%g), forward %s (%g), side %g, pitch %g, model %d%s",
                                      RideTypeName(me.type).c_str(), unsigned(me.type), s.height.Text().c_str(), std::round(s.height.Resolve(walk.seatH)),
                                      s.forward.Text().c_str(), std::round(s.forward.Resolve(walk.seatF)), s.side, s.pitch, int(s.model),
                                      setup.rideCamerasOwn ? "  (RideCameras.ini)" : "  (a mod's: not kept)");
                    const int th = font->Height() + 4;
                    uint32_t* px = canvas.Pixels();
                    for (int y = 4; y < 4 + th && y < H; y++)
                        for (int x = 0; x < W; x++)
                        {
                            uint32_t& c = px[size_t(y) * size_t(W) + size_t(x)];
                            c = (c & 0xFF000000u) | (((c >> 16 & 0xFF) / 4) << 16) | (((c >> 8 & 0xFF) / 4) << 8) | ((c & 0xFF) / 4);
                        }
                    canvas.DrawString(0x72, line, { 4, 6, W - 8, th }, TextCentreX, 0);
                }
        }
        const r3d::Camera cam = PoseCamera(walk.lastPose, W);
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        // (round 550, 4.3) the placement tool in the 3D view: its footprint on the ground, green where it can go and
        // red where not (a fence's or wall's line from its anchor), as the battle's outline
        if (tool)
        {
            uint32_t* out = canvas.Pixels();
            auto line3 = [&](double x0, double y0, double x1, double y1, uint32_t colour) {
                const int n = std::max(2, int(std::hypot(x1 - x0, y1 - y0) / 4));
                double lx = 0, ly = 0;
                bool have = false;
                for (int k = 0; k <= n; k++)
                {
                    const double t = double(k) / n, wx = x0 + (x1 - x0) * t, wy = y0 + (y1 - y0) * t;
                    double sx, sy, d;
                    if (!cam.Project(wx, wy, double(WalkGround(float(wx), float(wy))) + 1.5, W, H, sx, sy, d)) { have = false; continue; }
                    if (have)
                    {
                        const int m = std::max(1, int(std::max(std::abs(sx - lx), std::abs(sy - ly))));
                        for (int q = 0; q <= m; q++)
                        {
                            const int ix = int(lx + (sx - lx) * q / m), iy = int(ly + (sy - ly) * q / m);
                            for (int oy = 0; oy < 2; oy++)
                                if (ix >= 0 && ix < W && iy + oy >= 0 && iy + oy < H) out[size_t(iy + oy) * size_t(W) + size_t(ix)] = colour;
                        }
                    }
                    lx = sx; ly = sy; have = true;
                }
            };
            const PlaceTool& t = *tool;
            const uint32_t green = 0xFF20E020u, red = 0xFFE02020u;
            const double h = t.size * 0.5;
            const uint32_t c = (t.mode == 4 || t.scenery ? t.ok : t.endOk) ? green : red;
            line3(t.cx - h, t.cy - h, t.cx + h, t.cy - h, c);
            line3(t.cx + h, t.cy - h, t.cx + h, t.cy + h, c);
            line3(t.cx + h, t.cy + h, t.cx - h, t.cy + h, c);
            line3(t.cx - h, t.cy + h, t.cx - h, t.cy - h, c);
            if (t.mode != 4 && !t.scenery && t.presses % 2 == 1) line3(t.ax, t.ay, t.cx, t.cy, t.lineOk ? green : red);
        }
        for (const Unit& un : units)
        {
            if (!un.started || un.hidden || un.under) continue;
            if ((!Mine(un) && !setup.mat) || un.group < 0 || size_t(un.group) >= selected.size() || !selected[size_t(un.group)]) continue;
            double cx, cy, hw, hh;
            if (!WalkUnitRect(un, cam, W, H, cx, cy, hw, hh)) continue;
            const int l = int(cx - hw), t = int(cy - hh), rr = int(cx + hw), b = int(cy + hh);
            canvas.DrawSprite(5, 0, l + 8, t + 8);
            canvas.DrawSprite(5, 1, rr - 8, t + 8);
            canvas.DrawSprite(5, 2, l + 8, b - 8);
            canvas.DrawSprite(5, 3, rr - 8, b - 8);
            if (const Sprite* bar = res.GetSprite(7))
            {
                const int frames = bar->FrameCount();
                const int max = MaxHealth(un.type, un.players);
                const float damage = 1.0f - (max > 0 ? float(un.health) / float(max) : 1.0f);
                canvas.DrawSprite(7, std::clamp(int(float(frames) * damage), 0, std::max(0, frames - 1)), (l + rr) / 2, b - 8);
            }
        }
    }

    // (round 549, V034-PLAN.md 4.6, the owner: "making it so that you can take control of individual or lead units in
    // a first person way, such as martian tripods") riding a unit: the camera in it at its model's top, the battle
    // running; the keys drive it (its group's move order given toward where the view looks) and fire (an attack on
    // the unit in the sight, else force fire on the ground there), all through the battle's own orders
    // (round 549) one of the Martian HUD's pieces (its first frame) into a corner of the screen: cx 0 left, 1 right, 2
    // its middle at x; cy 0 its top at y, 1 its bottom at y (a corner: x, y unused, the screen's own corner). Each
    // piece is drawn for its own corner (UL top left, BR bottom right ...): it's mirrored to the corner asked for,
    // turned a quarter first if `turn` (across its corner's diagonal), and drawn `scale` times its size
    void BattleMap::DrawHudPiece(Canvas& canvas, int gtype, int cx, int cy, bool turn, int scale, int x, int y) const
    {
        const Sprite* sp = res.GetSprite(gtype);
        if (!sp) return;
        const IndexedImage img = sp->Decode(0);
        const int w = img.width, h = img.height;
        if (w <= 0 || h <= 0) return;
        std::vector<uint32_t> pic(size_t(w) * size_t(h), 0);
        Canvas small(pic.data(), w, h, res);
        small.DrawSprite(gtype, 0, 0, 0);
        // its own corner: the middle ones (UM 0x63, BM 0x66) sit on the top and bottom edges
        const bool ownRight = gtype == 0x64 || gtype == 0x67;
        const bool ownBottom = gtype == 0x65 || gtype == 0x66 || gtype == 0x67;
        const int k = std::max(1, scale);
        const int nw = turn ? h : w, nh = turn ? w : h;        // its size as drawn, before the scale
        const int dw = nw * k, dh = nh * k;
        const int W = canvas.Width(), H = canvas.Height();
        const int left = cx == 2 ? x - dw / 2 : (cx == 1 ? W - dw : 0);
        const int top = cx == 2 ? (cy == 1 ? y - dh : y) : (cy == 1 ? H - dh : 0);
        const bool wantRight = cx == 1, wantBottom = cy == 1;
        uint32_t* out = canvas.Pixels();
        for (int j = 0; j < dh; j++)
        {
            const int py = top + j;
            if (py < 0 || py >= H) continue;
            for (int i = 0; i < dw; i++)
            {
                const int px = left + i;
                if (px < 0 || px >= W) continue;
                // the drawn place back to the piece's: the corner asked for undone, the turn undone, its own corner
                int a = i / k, b = j / k;
                if (cx != 2 && wantRight) a = nw - 1 - a;
                if (cx != 2 && wantBottom) b = nh - 1 - b;
                if (cx == 2) { if (wantBottom != ownBottom) b = nh - 1 - b; }
                if (turn) std::swap(a, b);
                if (cx != 2 && ownRight) a = w - 1 - a;
                if (cx != 2 && ownBottom) b = h - 1 - b;
                const size_t at = size_t(b) * size_t(w) + size_t(a);
                if (img.pixels[at] == 0) continue;
                out[size_t(py) * size_t(W) + size_t(px)] = pic[at];
            }
        }
    }

    void BattleMap::WalkRide()
    {
        if (walk.ride >= 0)
        {
            walk.ride = -1;
            walk.frame.clear();
            SDL_Log("Walk about: out of the unit");
            return;
        }
        int pick = -1;
        for (size_t i = 0; i < units.size(); i++)
        {
            const Unit& u = units[i];
            if (!u.started || u.hidden || u.under || !Mine(u) || u.group < 0 || size_t(u.group) >= selected.size()) continue;
            if (IsBuilding(u)) continue;            // (round 550) machines only: a building isn't ridden
            if (selected[size_t(u.group)]) { pick = int(i); break; }
        }
        if (pick < 0 && walk.lastW > 0)
        {
            double wx = 0, wy = 0;
            int at = -1;
            if (WalkPick(walk.lastW / 2, walk.lastH / 2, wx, wy, &at) && at >= 0 && Mine(units[size_t(at)]) && !IsBuilding(units[size_t(at)])) pick = at;
        }
        if (pick < 0) { SDL_Log("Walk about: select one of your units (or put the sight on one) to ride it"); return; }
        if (walk.hudLayout < 0)
        {
            walk.hudLayout = setup.hudLayout;
            walk.hudSight = setup.hudSight;
            walk.rideThird = setup.rideView == 1;
        }
        walk.rideBack = 0;
        walk.seatFresh = true;          // (round 587: the seat's pitch and distance taken at the next update)
        walk.pitch = walk.rideThird ? -84.0f : 0.0f;       // (third person: looking down on it a little)
        const Unit& u = units[size_t(pick)];
        GlideFromHere();                    // (into it by a glide from where the view was)
        walk.ride = pick;
        walk.rideId = u.id;
        walk.rideTick = 0;
        if (walk.orbit) { walk.orbit = false; walk.watching = false; }
        walk.glideLeft = 0;
        walk.pitch = walk.rideThird ? -84.0f : 0.0f;
        // facing the way the view did, so the ride starts looking where you were
        WalkRun(true);
        WalkRideUpdate();
        SDL_Log("Walk about: riding unit %d (type %d): Up / W drives on where you look, Down / S halts, Left / Right turn, "
                "Space fires at the sight, R gets out", u.id, u.type);
    }

    void BattleMap::WalkRideUpdate()
    {
        if (walk.ride < 0) return;
        const Unit* u = size_t(walk.ride) < units.size() ? &units[size_t(walk.ride)] : nullptr;
        if (!u || u->id != walk.rideId || !u->started || u->hidden || u->health <= 0)
        {
            walk.ride = -1;
            walk.frame.clear();
            SDL_Log("Walk about: the unit ridden is gone");
            return;
        }
        const double ground = land.HeightAt(int(u->x), int(u->y));
        // (round 587, V034-PLAN.md 4.6, the owner: "the viewer height won't be the same for every model ... make it so
        // that it is easily adjustable for each unit") the seat from RideCameras.ini, in the unit's own frame (along
        // its heading, across it, over the ground), auto from its model: the front of its topmost part
        const double h = double(u->heading) * 0.000244140625 * 2.0 * Pi;
        const double c = std::cos(h), s = std::sin(h);
        std::vector<ridecam::Point> points;
        for (const Walk::ModelFace& m : walk.faces)
            if (m.unit == walk.ride)
                for (const auto& v : m.v)
                {
                    const double dx = v.x - u->x, dy = v.y - u->y;
                    points.push_back({ dx * c + dy * s, -dx * s + dy * c, v.z - ground });
                }
        double autoF = 0, autoH = 0;
        bool fromModel = setup.rideCamerasOn && ridecam::FromModel(points, autoF, autoH);
        if (!fromModel)
        {
            // the round 549 eye: over its middle, a little over its model's (or picture's) top
            double top = -1e9;
            for (const ridecam::Point& p : points) top = std::max(top, p.up + ground);
            for (const Walk::Sprite& sp : walk.sprites)
                if (sp.unit == walk.ride) top = std::max(top, double(sp.z) + double(sp.ay));
            autoF = 0;
            autoH = top > -1e8 ? std::max(12.0, top - ground + 4.0) : 40.0;
        }
        walk.seatF = autoF;
        walk.seatH = autoH;
        walk.seatModel = fromModel;
        if (setup.rideCamerasOn)
        {
            RideCamsRead(false);
            if (walk.seatType != u->type) { walk.seatType = u->type; walk.seatFresh = true; }
            walk.seat = walk.cams.For(u->type);
            // the type's section written the first time it's ridden, what auto found beside it
            if (!walk.cams.Has(u->type) && setup.rideCamerasOwn && !setup.rideCameras.empty() && !walk.camsWritten.count(u->type))
                RideCamsWrite(u->type);
        }
        else walk.seat = ridecam::Seat{};
        const ridecam::Seat& seat = walk.seat;
        const double eyeH = std::max(2.0, seat.height.Resolve(autoH));
        const double fwd = setup.rideCamerasOn ? seat.forward.Resolve(autoF) : 0.0, side = setup.rideCamerasOn ? seat.side : 0.0;
        walk.rideEye = float(eyeH);
        const double maxX = double(walk.texW * Walk::Step - 8), maxY = double(walk.texH * Walk::Step - 8);
        const double ex = std::clamp(u->x + c * fwd - s * side, 8.0, std::max(8.0, maxX));
        const double ey = std::clamp(u->y + s * fwd + c * side, 8.0, std::max(8.0, maxY));
        walk.x = float(ex);
        walk.y = float(ey);
        walk.eye = float(std::max(2.0, ground + eyeH - double(WalkGround(walk.x, walk.y))));
        if (walk.seatFresh)
        {
            // the look: third person down on it a little; first person the seat's pitch (degrees to the view's rows)
            const double W = walk.lastW > 0 ? walk.lastW : 640, H = walk.lastH > 0 ? walk.lastH : 480;
            const double focal = W * 0.5 / std::tan(70.0 * Pi / 360.0);
            walk.pitch = walk.rideThird ? -84.0f : float(std::tan(seat.pitch * Pi / 180.0) * focal * 480.0 / H);
            if (walk.rideThird || walk.rideBack <= 0) walk.rideBack = float(seat.behind);
            walk.seatFresh = false;
        }
        if (walk.rideThird)
        {
            // (round 549, the owner: "first and third person vehicle controls") behind it the way the view faces and
            // above it, the unit in view; the camera kept over the ground and on the map
            if (walk.rideBack <= 0) walk.rideBack = std::clamp(walk.rideEye * 4.0f, 120.0f, 400.0f);
            const double a = double(walk.angle) * Pi / 180.0;
            walk.x = float(std::clamp(u->x - std::cos(a) * walk.rideBack, 8.0, std::max(8.0, maxX)));
            walk.y = float(std::clamp(u->y - std::sin(a) * walk.rideBack, 8.0, std::max(8.0, maxY)));
            const double eyeZ = ground + walk.rideEye + (seat.above > 0 ? seat.above : walk.rideBack * 0.45);
            walk.eye = float(std::max(16.0, eyeZ - double(WalkGround(walk.x, walk.y))));
        }
        walk.frame.clear();
    }

    // (round 587) RideCameras.ini read: the first time, then again when its time changes (looked at every 30 calls,
    // about a second of riding); no file is [Default]'s autos
    void BattleMap::RideCamsRead(bool force)
    {
        if (setup.rideCameras.empty()) return;
        if (!force && walk.camsRead && ++walk.camsCheck < 30) return;
        walk.camsCheck = 0;
        std::error_code ec;
        const std::filesystem::path path = std::filesystem::path(std::u8string(setup.rideCameras.begin(), setup.rideCameras.end()));
        const auto time = std::filesystem::last_write_time(path, ec);
        if (!force && walk.camsRead && !ec && time == walk.camsTime) return;
        if (!force && walk.camsRead && ec && walk.camsTime == std::filesystem::file_time_type{}) return;
        walk.camsTime = ec ? std::filesystem::file_time_type{} : time;
        const bool again = walk.camsRead;
        walk.camsRead = true;
        std::string text;
        if (!ec)
        {
            const std::vector<uint8_t> bytes = ReadFileBytes(path);
            text.assign(bytes.begin(), bytes.end());
        }
        walk.cams = ridecam::Parse(text);
        walk.seatFresh = true;
        if (again) SDL_Log("Walk about: RideCameras.ini read again (%zu unit types)", walk.cams.types.size());
    }

    std::string BattleMap::RideTypeName(int type) const
    {
        if (!setup.units) return {};
        auto t = setup.units->find(type);
        return t != setup.units->end() && t->second.nameText ? res.String(t->second.nameText) : std::string();
    }

    // the type's section as the seat is now (the file's other sections kept as they are), then read again
    void BattleMap::RideCamsWrite(int type)
    {
        if (setup.rideCameras.empty() || !setup.rideCamerasOwn) return;
        walk.camsWritten.insert(type);
        const std::filesystem::path path = std::filesystem::path(std::u8string(setup.rideCameras.begin(), setup.rideCameras.end()));
        std::string text;
        {
            std::error_code ec;
            if (std::filesystem::exists(path, ec))
            {
                const std::vector<uint8_t> bytes = ReadFileBytes(path);
                text.assign(bytes.begin(), bytes.end());
            }
            else text = ridecam::Header();
        }
        std::string section = ridecam::Section(type, RideTypeName(type), walk.seat, walk.seatF, walk.seatH, walk.seatModel);
        section.erase(0, section.find('['));
        text = menulayout::ReplaceSection(text, type, section);
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << text;
        }
        SDL_Log("Walk about: unit type 0x%X's seat written to %s (height %s, forward %s, side %g, pitch %g)", unsigned(type),
                setup.rideCameras.c_str(), walk.seat.height.Text().c_str(), walk.seat.forward.Text().c_str(), walk.seat.side, walk.seat.pitch);
        RideCamsRead(true);
    }

    // (round 587) Ctrl with the riding keys: the seat moved a step (Shift: five), written for the type. In third person
    // Up / Down and PageUp / PageDown move the chase camera (Behind, Above) instead.
    bool BattleMap::WalkRideTune(int key)
    {
        if (walk.ride < 0 || size_t(walk.ride) >= units.size() || !setup.rideCamerasOn) return false;
        const Unit& u = units[size_t(walk.ride)];
        const double step = (SDL_GetModState() & SDL_KMOD_SHIFT) ? 10.0 : 2.0;
        ridecam::Seat seat = walk.seat;
        auto nudge = [&](ridecam::Value& v, double d) { v.amount += d; };
        if (walk.rideThird)
        {
            switch (key)
            {
            case SDLK_UP: seat.behind = std::max(20.0, (seat.behind > 0 ? seat.behind : walk.rideBack) - step * 5); break;
            case SDLK_DOWN: seat.behind = std::min(800.0, (seat.behind > 0 ? seat.behind : walk.rideBack) + step * 5); break;
            case SDLK_PAGEUP: seat.above = (seat.above > 0 ? seat.above : walk.rideBack * 0.45) + step * 2; break;
            case SDLK_PAGEDOWN: seat.above = std::max(1.0, (seat.above > 0 ? seat.above : walk.rideBack * 0.45) - step * 2); break;
            default: return false;
            }
            walk.rideBack = float(seat.behind);
        }
        else
        {
            switch (key)
            {
            case SDLK_UP: nudge(seat.forward, step); break;
            case SDLK_DOWN: nudge(seat.forward, -step); break;
            case SDLK_RIGHT: seat.side += step; break;
            case SDLK_LEFT: seat.side -= step; break;
            case SDLK_PAGEUP: nudge(seat.height, step); break;
            case SDLK_PAGEDOWN: nudge(seat.height, -step); break;
            case SDLK_HOME: seat.pitch = std::min(80.0, seat.pitch + step / 2); break;
            case SDLK_END: seat.pitch = std::max(-80.0, seat.pitch - step / 2); break;
            case SDLK_M: seat.model = !seat.model; break;
            case SDLK_BACKSPACE: seat = walk.cams.For(-1); break;     // ([Default]'s: auto again)
            default: return false;
            }
        }
        walk.seat = seat;
        walk.seatFresh = true;
        walk.tuneUntil = SDL_GetTicks() + 5000;
        if (setup.rideCamerasOwn) RideCamsWrite(u.type);
        else
        {
            // (a mod's file: the seat as moved for this ride, not kept)
            walk.cams.types[u.type].values["height"] = seat.height.Text();
            walk.cams.types[u.type].values["forward"] = seat.forward.Text();
            walk.cams.types[u.type].values["side"] = std::to_string(seat.side);
            walk.cams.types[u.type].values["pitch"] = std::to_string(seat.pitch);
            walk.cams.types[u.type].values["model"] = seat.model ? "1" : "0";
            walk.cams.types[u.type].values["behind"] = std::to_string(seat.behind);
            walk.cams.types[u.type].values["above"] = std::to_string(seat.above);
        }
        WalkRideUpdate();
        return true;
    }

    void BattleMap::WalkRideKey(int forward, int turn, bool fire)
    {
        if (walk.ride < 0 || size_t(walk.ride) >= units.size()) return;
        const Unit& u = units[size_t(walk.ride)];
        walk.angle = std::fmod(walk.angle + float(turn) * 8.0f + 360.0f, 360.0f);
        if (forward > 0)
        {
            const double a = double(walk.angle) * Pi / 180.0;
            const double reach = 240.0;
            const int maxX = walk.texW * Walk::Step - 8, maxY = walk.texH * Walk::Step - 8;
            const int tx = std::clamp(int(u.x + std::cos(a) * reach), 8, std::max(8, maxX));
            const int ty = std::clamp(int(u.y + std::sin(a) * reach), 8, std::max(8, maxY));
            Issue({ game::BattleMove, 0, { u.group }, { tx, ty } });
            walk.rideTick = 10;
        }
        else if (forward < 0) Issue({ game::BattleHalt, 0, { u.group }, {} });
        if (fire && walk.lastW > 0)
        {
            double wx = 0, wy = 0;
            int at = -1;
            if (WalkPick(walk.lastW / 2, walk.lastH / 2, wx, wy, &at))
            {
                if (at >= 0 && !Mine(units[size_t(at)])) Issue({ game::BattleAttack, 0, { u.group }, { units[size_t(at)].id } });
                else Issue({ game::BattleForceFire, 0, { u.group }, { int(wx), int(wy) } });
            }
        }
    }

    bool BattleMap::WalkOnPanels(int px, int py) const
    {
        if (!walk.running || walk.ride >= 0) return false;
        const int hx = HudX(px), hy = HudY(py);
        return GroupIconAt(hx, hy) >= 0 || InMinimap(hx, hy);
    }

    bool BattleMap::WalkRawMouse(int px, int py) const
    {
        if (!walk.on) return false;
        if (!popup.empty() || infoPage || endBox) return true;
        return setup.build && setup.build->WindowOpen() && setup.build->WindowHit(HudX(px), HudY(py)) >= 0;
    }

    void BattleMap::WalkRideAim()
    {
        if (walk.ride < 0 || !tool || walk.lastW <= 0 || !popup.empty()) return;
        int px = walk.lastW / 2, py = walk.lastH / 2;
        if (!WalkMouse(px, py, true, true)) return;        // (the ground under the sight, not a unit's point)
        mouseX = ViewX(px);
        mouseY = ViewY(py);
    }

    void BattleMap::WalkToMinimap(int hx, int hy)
    {
        MinimapScroll(hx, hy);
        const int cx = scrollX + viewW / 2;
        const int cy = land.ScreenYToWorldY(cx, scrollY + viewH / 2);
        walk.watching = false;
        if (walk.orbit) { walk.fx = float(cx); walk.fy = float(cy); walk.fzOff = 0; OrbitPlace(); }
        else { walk.x = float(cx); walk.y = float(cy); }
        walk.frame.clear();
        SDL_Log("Walk about: to %d,%d from the minimap", cx, cy);
    }

    // (round 548, V034-PLAN.md 4.4) watching: the view from above drifts to where the fighting is (the flying
    // effects' middle, else the units') and slowly turns round it
    void BattleMap::WalkWatch()
    {
        double sx = 0, sy = 0, n = 0;
        for (const Effect& e : effects) if (e.alive) { sx += e.x; sy += e.y; n += 1; }
        if (n < 1)
            for (const Unit& u : units) if (u.started && !u.hidden && !u.under) { sx += u.x; sy += u.y; n += 1; }
        if (n >= 1)
        {
            walk.fx += float((sx / n - walk.fx) * 0.02);
            walk.fy += float((sy / n - walk.fy) * 0.02);
            OrbitSettle();
        }
        walk.angle = std::fmod(walk.angle + 0.15f + 360.0f, 360.0f);
        OrbitPlace();
    }

    // (round 546) each of the unit's WOF parts as it stands posed (the battle paused), shadows left out, through the
    // table the battle draws it with; fog and point lights as the walk's pictures have them (none)
    BattleMap::Upright BattleMap::WalkUpright(int unit) const
    {
        Upright up;
        if (unit < 0 || size_t(unit) >= units.size()) return up;
        const Unit& u = units[size_t(unit)];
        if (u.wof) up.ok = u.wof->LevelMap(land, up.q, up.off);
        return up;
    }

    std::array<double, 2> BattleMap::WalkFraction(int unit) const
    {
        if (unit < 0 || size_t(unit) >= units.size()) return { 0, 0 };
        const Unit& u = units[size_t(unit)];
        const int x = int(u.x), y = int(u.y);
        if (!u.wof || !u.wof->PosedAt(x, y)) return { 0, 0 };
        return { double(u.x) - x, double(u.y) - y };
    }

    // (the owner: "the unit gun turrets seem to wobble as the unit moves") a part is posed at a whole world point of
    // its own (BattleMap::PoseParts: its unit's rounded point, or its offset cut to whole units), so with only the
    // unit's fraction added it moved up to a unit against the hull from one update to the next. It's put back where
    // the unrounded hull holds it
    std::array<double, 3> BattleMap::WalkPartShift(int unit, const WofInstance* part) const
    {
        if (unit < 0 || size_t(unit) >= units.size()) return { 0, 0, 0 };
        const Unit& u = units[size_t(unit)];
        if (!u.wof || part == u.wof) return { 0, 0, 0 };
        for (const Attached& p : u.attached)
        {
            if (p.wof != part) continue;
            const std::array<int, 3> posed = part->PosePoint();
            const std::array<double, 2> fine = WalkFraction(unit);
            if (p.piece >= 0)
                if (double at[3]; u.wof->SmoothWorldPoint(land, p.piece, p.vertex, at))
                    return { at[0] - posed[0], at[1] - posed[1], at[2] - posed[2] };
            // at its offset turned with the unit: that point unrounded, and the ground's rise from the unit to it
            // taken from the 3D view's ground (the game's whole heights step)
            const double a = double(u.heading & 0xFFF) * 2.0 * Pi / 4096.0, c = std::cos(a), s = std::sin(a);
            const double x = double(u.x) + p.ox * c - p.oy * s, y = double(u.y) + p.ox * s + p.oy * c;
            const double z = double(u.wof->PosePoint()[2]) + p.oz
                           + double(WalkGround(float(x), float(y))) - double(WalkGround(u.x, u.y));
            return { x - fine[0] - posed[0], y - fine[1] - posed[1], z - posed[2] };
        }
        return { 0, 0, 0 };
    }

    void BattleMap::WalkModels(int unit)
    {
        // (the owner: units "at an angle") every part stood upright with the unit's model. unit -1: the models that
        // are no unit's (the bridges' segments, scenery that's a WOF; the owner: "bridges seem to be missing"), each
        // upright by its own pose (a bridge's stitched points are the joints' own, level already)
        const Upright unitUp = WalkUpright(unit);
        std::vector<WofInstance::Face> faces;
        for (const ViewObject& o : objects)
        {
            if (o.unit != unit || !o.wof || o.wof->Shadow()) continue;
            const ShadeTable* shade = ShadeFor(o);
            if (!shade || shade->Levels() <= 0) continue;
            auto lv = walk.levels.find(shade);
            if (lv == walk.levels.end())
            {
                std::vector<const uint32_t*> l;
                for (int k = 0; k < shade->Levels(); k++) l.push_back(shade->Level(k));
                lv = walk.levels.emplace(shade, std::move(l)).first;
            }
            faces.clear();
            // lit as the battle lights it: its lights (the lamps, the flashes, the fires) and its fog level
            o.wof->Faces(sun, faces, walk.faceLights, setup.wofBrightness, float(o.bright) * (1.0f / 255.0f), &land);
            const std::array<double, 2> fine = WalkFraction(unit);
            const std::array<double, 3> shift = WalkPartShift(unit, o.wof);
            Upright up = unitUp;
            if (unit < 0) up.ok = o.wof->LevelMap(land, up.q, up.off);
            // (the owner: "some units textures flicker as they move around") faces in one plane (a marking over the
            // hull) fought in the depth buffer: each one in a plane an earlier face of the part has taken is pulled a
            // little towards the eye, the later more (the battle draws the later over the earlier)
            std::map<std::array<int64_t, 4>, int> planes;
            r3d::Order order = WalkOrderOf(o);
            const size_t firstFace = walk.faces.size();
            // (the owner: "bridge objects seem to overlap the larger units if they are next to them") a bridge is
            // ground to stand on: by the battle's order a whole segment went over a unit beside it
            bool deck = false;
            if (unit < 0)
                for (const BridgeLink& b : bridgeLinks)
                    deck = deck || std::find(b.segments.begin(), b.segments.end(), o.wof) != b.segments.end();
            for (const WofInstance::Face& f : faces)
            {
                Walk::ModelFace m;
                m.id = (o.part + 1) << 24 ^ f.id;      // (its part: the objects are sorted again as they move)
                {
                    const double ax = f.s[1][0] - f.s[0][0], ay = f.s[1][1] - f.s[0][1], az = f.s[1][2] - f.s[0][2];
                    const double bx = f.s[2][0] - f.s[0][0], by = f.s[2][1] - f.s[0][1], bz = f.s[2][2] - f.s[0][2];
                    double nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
                    const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    if (len > 1e-9)
                    {
                        nx /= len; ny /= len; nz /= len;
                        if (nx < 0 || (nx == 0 && (ny < 0 || (ny == 0 && nz < 0)))) { nx = -nx; ny = -ny; nz = -nz; }
                        const double d = nx * f.s[0][0] + ny * f.s[0][1] + nz * f.s[0][2];
                        const std::array<int64_t, 4> key{ std::llround(nx * 50), std::llround(ny * 50), std::llround(nz * 50), std::llround(d / 2.0) };
                        m.bias = 0.5 * double(planes[key]++);
                    }
                }
                m.tex.px = f.tex;
                m.tex.size = f.texSize;
                m.tex.levels = lv->second.data();
                m.tex.levelCount = int(lv->second.size());
                m.tex.masked = f.masked;
                int u0 = 255, v0 = 255, u1 = 0, v1 = 0;
                for (int k = 0; k < 3; k++)
                {
                    m.v[k].x = f.s[k][0]; m.v[k].y = f.s[k][1]; m.v[k].z = f.s[k][2];
                    m.v[k].x += shift[0]; m.v[k].y += shift[1]; m.v[k].z += shift[2];
                    up.Move(m.v[k].x, m.v[k].y, m.v[k].z);
                    m.v[k].x += fine[0]; m.v[k].y += fine[1];
                    m.v[k].u = f.uv[k][0]; m.v[k].v = f.uv[k][1];
                    m.v[k].light = f.light[k];
                    u0 = std::min<int>(u0, f.uv[k][0]); u1 = std::max<int>(u1, f.uv[k][0]);
                    v0 = std::min<int>(v0, f.uv[k][1]); v1 = std::max<int>(v1, f.uv[k][1]);
                }
                // the texels the game's filler reaches: its far edges not drawn
                m.tex.u0 = u0; m.tex.u1 = std::max(u0, u1 - 1);
                m.tex.v0 = v0; m.tex.v1 = std::max(v0, v1 - 1);
                if (setup.smooth3D > 0 && unit >= 0)
                    if (const std::vector<uint8_t>* big = WalkBig(f.tex, f.texSize, m.tex.width, *shade)) WalkUseBig(m, *big);
                m.unit = unit;
                m.order = order; m.ordered = true;
                // (pushed back a little, so what stands on the deck isn't lost in it)
                if (deck) { m.deck = true; m.bias -= Walk::DeckSink; }
                walk.faces.push_back(m);
            }
            WalkSmooth(firstFace);
            if (unit < 0 && walk.faces.size() > firstFace)
            {
                // (no unit's: its x and foot where its faces are)
                double sx = 0, sy = 0, low = 1e18;
                for (size_t k = firstFace; k < walk.faces.size(); k++)
                    for (const r3d::Vertex& v : walk.faces[k].v) { sx += v.x; sy += v.y; low = std::min(low, v.z); }
                const double n = 3.0 * double(walk.faces.size() - firstFace);
                order.kx = order.rx = float(sx / n); order.ry = float(sy / n); order.rz = float(low);
                for (size_t k = firstFace; k < walk.faces.size(); k++) walk.faces[k].order = order;
            }
        }
    }

    // (round 547) a building's model as a mesh: the texture pack's OBJ / glTF / GLB for it where there is one (beside its
    // picture, docs/MODELS.md), else its points fitted to its picture (IobMesh); made once a walk, kept by model
    const IobMesh* BattleMap::WalkIobMesh(const IsoModel* im)
    {
        if (!im) return nullptr;
        if (auto f = walk.iobMeshes.find(im); f != walk.iobMeshes.end()) return &f->second;
        IobMesh mesh;
        bool fromPack = false;
        std::string source = "pack";
        int key = -1;
        for (const auto& [k, m] : models) if (&m == im) { key = k; break; }
        if (key >= 0 && setup.textures)
        {
            const int gtype = key & ~OtherModelKey;
            const bool civilOther = (key & OtherModelKey) != 0;
            auto folder = setup.textureFolders.find(gtype);
            const GType* g = res.FindGType(gtype);
            if (folder != setup.textureFolders.end() && g)
                if (auto path = setup.textures->FindModel(folder->second, textures::Stem(g->file), civilOther))
                {
                    const std::vector<uint8_t> bytes = ReadFileBytes(*path);
                    std::string ext = path->extension().string();
                    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
                    std::vector<std::string> warnings;
                    const auto pieces = ext == ".obj" ? ParseObj(std::string(bytes.begin(), bytes.end()), warnings) : ParseGltf(bytes, warnings);
                    mesh = IobMeshFromPieces(im->model, pieces, warnings);
                    fromPack = mesh.ok;
                    const std::string name = (civilOther ? "civilwar/" : "") + folder->second + "/" + path->filename().string();
                    if (packWarned.insert("iobmodel:" + name).second)
                    {
                        SDL_Log(mesh.ok ? "Texture pack: building model %s (Walk about)" : "Texture pack: building model %s not used", name.c_str());
                        for (const std::string& w : warnings) SDL_Log("  %s", w.c_str());
                    }
                }
        }
        // (MODERN, the map edit panel) a turned model's own mesh, made with it (TurnIob)
        if (!fromPack && key >= 0 && (key & TurnedModelKey))
            if (auto t = turnedMeshes.find(key); t != turnedMeshes.end())
            {
                mesh = t->second;
                fromPack = mesh.ok;
                source = "turned";
            }
        // (round 606, core/Station.h) a made building's own mesh, every face (the backs too) in a texture of its own
        if (!fromPack && key >= 0)
            if (const int heading = station::HeadingOf(key & ~OtherModelKey); heading >= 0)
            {
                mesh = station::Make(heading).mesh;
                fromPack = mesh.ok;
                source = "station";
            }
        if (!fromPack)
        {
            // (round 550, the owner: "get rid of the mirroring as well in general": round 548's mirrored backs made
            // a second roof on buildings that aren't the same front and back, so the picture's own faces only)
            // (the owner: the factories off their chimneys' middle) the plan centred on the object's point, but not for a
            // model a unit's building draws in parts (the bases', the power plant's: their point is the whole one's)
            const bool unitPart = std::any_of(objects.begin(), objects.end(), [&](const ViewObject& v) { return v.model == im && v.unit >= 0; });
            mesh = BuildIobMesh(im->model, IsoObject::HalfWidth(im->model), IsoObject::OffsetY(im->model), !unitPart);
            source = unitPart ? "fit" : "fit centred";
            // (the owner: "Some units and buildings are not flat on the ground and are at an angle") the fit keeps
            // the lean the picture was drawn with (its camera's, as the models' -110: the fence posts lean away);
            // the 3D view turns the mesh so its own up is the world's, round its middle, its lowest point kept on
            // the ground. Only a lean up to 30 degrees (more is the fit's mistake, not a camera's); the picture's
            // places for the corners stay. (Here only: the OBJ export keeps the fit as it is.)
            const double ux = mesh.up[0], uy = mesh.up[1], uz = mesh.up[2];
            if (std::getenv("WOWENGINE_WALK_WHY"))
                SDL_Log("Walk about: building model %d (%s) fitted (ok %d, rms %.2f), leaning %.1f degrees (up %.3f,%.3f,%.3f), level fit %.3f (%s), turned %.1f, plan x %.1f deg (x%.2f) z %.1f deg (x%.2f)", key, [&] { const GType* gt = key >= 0 ? res.FindGType(key & ~OtherModelKey) : nullptr; return gt ? gt->file.c_str() : "?"; }(), int(mesh.ok), mesh.rms,
                        std::acos(std::clamp(uz, -1.0, 1.0)) * 180.0 / Pi, ux, uy, uz, mesh.levelFit, mesh.level ? "used" : "not used", mesh.levelTurn, mesh.planAxes[0], mesh.planAxes[1], mesh.planAxes[2], mesh.planAxes[3]);
            // (the owner: buildings "still wonky") the level fit where the picture fits one: the model's height
            // straight up, only turned about it (IobMesh::level); else the fit stood up as below
            // (the owner: "still very angled ... in Glasgow") a model whose y moves its picture across by more than 15%
            // of its scale doesn't keep its height on its y (the terraces turned 90 degrees, LH*_90F): stood up on it, it
            // leant the other way. Those are boxes (below)
            const bool levelTrusted = mesh.level && mesh.levelFit <= 0.15;
            if (mesh.ok && levelTrusted)
            {
                for (IobMesh::Face& fc : mesh.faces)
                    for (IobMesh::Corner& cr : fc.c) { cr.x = cr.lx; cr.y = cr.ly; cr.z = cr.lz; }
                mesh.up[0] = 0; mesh.up[1] = 0; mesh.up[2] = 1;
                source += ", levelled";
            }
            else if (mesh.ok && !mesh.faces.empty() && uz > std::cos(30.0 * Pi / 180.0) && uz < 1.0 - 1e-9)
            {
                // the turn taking up to (0, 0, 1): about up x z = (uy, -ux, 0), Rodrigues' with |k| = sin, uz = cos
                const double kx = uy, ky = -ux, c = uz, f = 1.0 / (1.0 + c);
                const double q[3][3] = { { 1 - ky * ky * f,  kx * ky * f,     ky },
                                         { kx * ky * f,      1 - kx * kx * f, -kx },
                                         { -ky,              kx,              1 - (kx * kx + ky * ky) * f } };
                double mx = 0, my = 0, low = 1e300;
                size_t n = 0;
                for (const IobMesh::Face& fc : mesh.faces)
                    for (const IobMesh::Corner& cr : fc.c) { mx += cr.x; my += cr.y; low = std::min(low, cr.z); n++; }
                mx /= double(n); my /= double(n);
                double newLow = 1e300;
                for (IobMesh::Face& fc : mesh.faces)
                    for (IobMesh::Corner& cr : fc.c)
                    {
                        const double x = cr.x - mx, y = cr.y - my, z = cr.z - low;
                        cr.x = mx + q[0][0] * x + q[0][1] * y + q[0][2] * z;
                        cr.y = my + q[1][0] * x + q[1][1] * y + q[1][2] * z;
                        cr.z = low + q[2][0] * x + q[2][1] * y + q[2][2] * z;
                        newLow = std::min(newLow, cr.z);
                    }
                for (IobMesh::Face& fc : mesh.faces)
                    for (IobMesh::Corner& cr : fc.c) cr.z += low - newLow;
                mesh.up[0] = 0; mesh.up[1] = 0; mesh.up[2] = 1;
                source += ", stood up " + std::to_string(int(std::lround(std::acos(std::clamp(uz, -1.0, 1.0)) * 180.0 / Pi))) + " deg";
            }
            // (the owner: "for the buildings that are too badly broken couldn't you just make a basic building
            // model to replace them and use the textures from the old model?") a fit too far from its picture to
            // stand for it: a box with the picture laid on it (BoxIobMesh), not the picture standing flat. Not a
            // model with no faces to fit (the trees and hedges: no geometry, so no building; they stay pictures).
            // WOWENGINE_WALK_BOXES=1: every fitted building so (to compare)
            const char* boxWhich = std::getenv("WOWENGINE_WALK_BOXES");
            const GType* boxGt = key >= 0 ? res.FindGType(key & ~OtherModelKey) : nullptr;
            const bool boxAll = boxWhich && (std::string(boxWhich) == "1" || (boxGt && boxGt->file.find(boxWhich) != std::string::npos));
            // (the owner: "Fix the terraces") a fit's lowest corner on the ground. A picture's pixel is a line of points
            // the battle's view can't tell apart (its y and height traded at kH : kY), and the fit may take it off the
            // ground: the terraces facing 0 degrees (LH17/LH19/LH2_00F), levelled after a turn of some 23 degrees,
            // stood with their lowest corner 12 above it (every other fit on sector 30 within 4.7). WalkIob took the
            // lowest corners straight down to the ground, which moved them 9 pixels below their picture's. So the
            // whole mesh slides down that line till its lowest corner is at 0: its picture just as the battle has it,
            // standing on the ground (moved back as much as down, near enough: kH / kY is 0.98)
            const double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
            if (mesh.ok && !mesh.faces.empty())
            {
                double low = 1e300;
                for (const IobMesh::Face& fc : mesh.faces) for (const IobMesh::Corner& cr : fc.c) low = std::min(low, cr.z);
                if (std::abs(low) > 0.25)
                {
                    for (IobMesh::Face& fc : mesh.faces)
                        for (IobMesh::Corner& cr : fc.c) { cr.z -= low; cr.y -= low * kH / kY; }
                    if (std::abs(low) >= 1.0) source += ", grounded " + std::to_string(int(std::lround(low)));
                }
            }
            // the fit as the 3D view will stand it, seen the battle's way: each of the picture's corners against its own
            // pixel (the patch (u, v) at (-halfWidth + u, offsetY + v) from the object's point, which the mesh stands
            // on). The fit's rms is the patches' boxes against its triangles, before it's levelled; every fit on sector
            // 30 keeps within 0.1 of its pixels. Past 6 pixels (a fit gone wrong somewhere else): a box (which lines up)
            double projWorst = 0;
            if (mesh.ok)
            {
                const double hw = IsoObject::HalfWidth(im->model), oy = IsoObject::OffsetY(im->model);
                for (const IobMesh::Face& fc : mesh.faces)
                    if (fc.patch >= 0)
                        for (const IobMesh::Corner& cr : fc.c)
                            projWorst = std::max(projWorst, std::hypot(cr.x - (-hw + cr.u), kY * cr.y - kH * cr.z - (oy + cr.v)));
            }
            const bool projBad = projWorst > 6.0;
            if (std::getenv("WOWENGINE_WALK_WHY") && mesh.ok)
                SDL_Log("Walk about: building model %d seen the battle's way: its corners within %.1f pixels of the picture's%s (%s)", key, projWorst, projBad ? " (too far: a box)" : "", source.c_str());
            if ((!mesh.ok && !mesh.faces.empty()) || (mesh.ok && (boxAll || !levelTrusted || projBad)))
            {
                IobMesh box = BoxIobMesh(im->model, IsoObject::HalfWidth(im->model), IsoObject::OffsetY(im->model));
                if (box.ok)
                {
                    if (std::getenv("WOWENGINE_WALK_WHY"))
                    {
                        double y0 = 1e300, y1 = -1e300, z1 = 0, by0 = 1e300, by1 = -1e300, bz1 = 0;
                        for (const IobMesh::Face& fc : mesh.faces) for (const IobMesh::Corner& cr : fc.c) { y0 = std::min(y0, cr.y); y1 = std::max(y1, cr.y); z1 = std::max(z1, cr.z); }
                        for (const IobMesh::Face& fc : box.faces) for (const IobMesh::Corner& cr : fc.c) { by0 = std::min(by0, cr.y); by1 = std::max(by1, cr.y); bz1 = std::max(bz1, cr.z); }
                        SDL_Log("Walk about: building model %d a box (fit ok %d): fit's plan %.0f..%.0f, height %.0f; box's %.0f..%.0f, %.0f",
                                key, int(mesh.ok), y0, y1, z1, by0, by1, bz1);
                    }
                    mesh = std::move(box);
                    source = "box";
                }
            }
        }
        walk.iobSource[im] = source;
        return &walk.iobMeshes.emplace(im, std::move(mesh)).first->second;
    }

    void BattleMap::WalkIobFoot(const ViewObject& o, double& fx, double& fy, double& fz, double& lift) const
    {
        // (the owner: buildings not where the battle's view has them) the mesh stands from the world point the battle
        // put the object at, its screen point ProjectY of it: the mesh was fitted to the picture about that point.
        // It was found back from the screen point by ScreenYToWorldY, which gives a landscape row's line half a cell
        // behind the row it finds: every building 0.5 to 1.5 cells (14 to 52 world units) north of its picture
        fx = o.x;
        lift = 0;
        if (o.prop >= 0 && size_t(o.prop) < props.size())
        {
            // a prop's point as the battle's view projects it (BattleMap.cpp: its ints, the ground's height plus its own)
            // (MODERN, the map edit panel) raised or sunk: it stands that far from the ground (no foot stretched to it)
            const Prop& p = props[size_t(o.prop)];
            fy = int(p.y);
            if (std::abs(p.z) >= 0.5f) lift = p.z;
            fz = double(int(float(land.HeightAt(int(p.x), int(p.y))) + p.z));
            return;
        }
        if (o.unit >= 0 && size_t(o.unit) < units.size() && o.part >= 0)
        {
            // a unit's building's part: the unit's point plus the part's offset, on the unit's ground plus its height
            const Unit& u = units[size_t(o.unit)];
            for (const Attached& a : u.attached)
                if (a.part == o.part)
                {
                    fy = int(u.y) + a.oy;
                    lift = a.oz;
                    fz = land.HeightAt(int(u.x), int(u.y)) + a.oz;
                    return;
                }
        }
        // else the ground's point the screen point shows, to the world unit: the nearest row (from the near edge in)
        // the battle's projection puts at or above it, as ScreenYToWorldY looks but not by whole cells
        const int maxY = int((int64_t(land.Height() - 1) * land.Cell()) >> 16);
        fy = 0;
        for (int y = maxY; y >= 0; y--)
            if (land.ProjectY(y, land.HeightAt(o.x, y)) <= o.y) { fy = y; break; }
        fz = land.HeightAt(int(fx), int(fy));
    }

    bool BattleMap::WalkIobTrueFoot(const ViewObject& o, double& x, double& y, double& z) const
    {
        // the world point the battle placed the object at (its screen point is ProjectY of this)
        if (o.prop >= 0 && size_t(o.prop) < props.size())
        {
            const Prop& p = props[size_t(o.prop)];
            x = p.x; y = p.y; z = land.HeightAt(int(p.x), int(p.y)) + p.z;
            return true;
        }
        if (o.unit >= 0 && size_t(o.unit) < units.size() && o.part >= 0)
        {
            const Unit& u = units[size_t(o.unit)];
            for (const Attached& a : u.attached)
                if (a.part == o.part)
                {
                    x = int(u.x) + a.ox; y = int(u.y) + a.oy;
                    z = land.HeightAt(int(u.x), int(u.y)) + a.oz;
                    return true;
                }
        }
        return false;
    }

    void BattleMap::WalkIobPlace(const ViewObject& o, const IobMesh& mesh, std::vector<std::array<double, 3>>& out) const
    {
        // each face's corners where the 3D view stands them (WalkIob's own points)
        double fx, fy, fz, lift;
        WalkIobFoot(o, fx, fy, fz, lift);
        // (the owner: buildings "floating off the ground at an angle") the mesh stands at the ground's height under
        // its screen point; on a slope its foot on the low side hung in the air. Its foot (the corners at its
        // lowest) is taken down to the 3D view's ground where that's below it: its walls reach the ground.
        // (the owner: "Fix hillside bases") straight down, that put the foot below the picture's, 10 to 28 pixels
        // on the bases' hillsides (He_Mpodz, F_arm2). So each hanging corner goes down the battle's line of sight
        // instead (back kH / kY as much as down: the same pixel in the battle's view) till it meets the ground: the
        // picture as the battle has it, the wall's foot tucked under to the ground. Where the ground falls away as
        // fast as that line (no meeting within 4 times the drop and 16 more), straight down as before
        const double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
        const double back = kH / kY;
        auto toGround = [&](std::array<double, 3>& v) {
            const double g0 = WalkGround(float(v[0]), float(v[1]));
            const double hang = v[2] - g0;
            if (hang <= 0) return;
            auto above = [&](double t) { return (v[2] - t) - double(WalkGround(float(v[0]), float(v[1] - back * t))); };
            const double limit = 4.0 * hang + 16.0;
            double lo = 0, hi = -1;
            for (double t = 0.5; t <= limit; t += 0.5)
            {
                if (above(t) <= 0) { hi = t; break; }
                lo = t;
            }
            if (hi < 0) { v[2] = g0; return; }
            for (int i = 0; i < 12; i++) { const double mid = 0.5 * (lo + hi); (above(mid) <= 0 ? hi : lo) = mid; }
            v[1] -= back * hi; v[2] -= hi;
        };
        double meshLow = 1e300;
        for (const IobMesh::Face& f : mesh.faces) for (const IobMesh::Corner& c : f.c) meshLow = std::min(meshLow, c.z);
        out.clear();
        out.reserve(mesh.faces.size() * 3);
        // (the owner: "Look into pods") a part stands on its unit's ground (the building's ground, flat under all its
        // parts) and where the hill rises under it, the 3D view's ground covered it: the Martian bases' pods and guns
        // on the skirmish's hillside 30 to 40 under it, only their tops showing (the battle's view draws a picture
        // over the ground, so nothing of it is hidden there). Its foot under the ground, the whole mesh goes up the
        // battle's line of sight (forward kH / kY as much as up: the same pixels) till no foot corner is more than
        // half a unit under it; the foot's corners left hanging then come down to it (toGround). Not one sunk on
        // purpose (the map edit panel's lowered props)
        double rise = 0;
        if (lift >= 0)
        {
            auto deepest = [&](double t) {
                double d = -1e300;
                for (const IobMesh::Face& f : mesh.faces)
                    for (const IobMesh::Corner& c : f.c)
                        if (c.z < meshLow + 3.0)
                            d = std::max(d, double(WalkGround(float(fx + c.x), float(fy + c.y + back * t))) - (fz + c.z + t));
                return d;
            };
            if (deepest(0) > 0.5)
            {
                double lo = 0, hi = -1;
                for (double t = 1.0; t <= 256.0; t += 1.0)
                {
                    if (deepest(t) <= 0.5) { hi = t; break; }
                    lo = t;
                }
                if (hi > 0)
                {
                    for (int i = 0; i < 10; i++) { const double mid = 0.5 * (lo + hi); (deepest(mid) <= 0.5 ? hi : lo) = mid; }
                    rise = hi;
                }
            }
        }
        for (const IobMesh::Face& f : mesh.faces)
            for (const IobMesh::Corner& c : f.c)
            {
                std::array<double, 3> v{ fx + c.x, fy + c.y + back * rise, fz + c.z + rise };
                if ((lift == 0 || rise > 0) && c.z < meshLow + 3.0) toGround(v);
                out.push_back(v);
            }
    }

    BattleMap::WalkAlignment BattleMap::WalkIobAlign(const ViewObject& o, const IobMesh& mesh) const
    {
        // (the owner: buildings not where the battle's view has them) each of the picture's own corners as the
        // battle's flat projection shows its 3D point, against where the 2D picture draws that pixel: the
        // patch (u, v) at (o.x - halfWidth + u, o.y + offsetY + v)
        WalkAlignment a;
        const double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
        const double top = land.TopY();
        double fx, fy, fz, lift;
        WalkIobFoot(o, fx, fy, fz, lift);
        a.footX = fx - o.x;
        a.footY = kY * fy - kH * fz + top - o.y;
        double tx, ty, tz;
        if (WalkIobTrueFoot(o, tx, ty, tz))
        {
            a.hasTrue = true;
            a.trueDX = fx - tx; a.trueDY = fy - ty; a.trueDZ = fz - tz;
            a.trueZ = tz;
        }
        std::vector<std::array<double, 3>> at;
        WalkIobPlace(o, mesh, at);
        const IobModel& m = o.model->model;
        const double ox = o.x - IsoObject::HalfWidth(m), oy = o.y + IsoObject::OffsetY(m);
        double sx = 0, sy = 0, sxx = 0;
        size_t n = 0, k = 0;
        // the outlines too (every mesh, a box's as well): the mesh's in the flat projection, the picture's drawn pixels'
        double bx0 = 1e300, by0 = 1e300, bx1 = -1e300, by1 = -1e300;
        for (const std::array<double, 3>& v : at)
        {
            const double px = v[0], py = kY * v[1] - kH * v[2] + top;
            bx0 = std::min(bx0, px); bx1 = std::max(bx1, px); by0 = std::min(by0, py); by1 = std::max(by1, py);
        }
        {
            const IndexedImage& pic = mesh.picture;
            int px0 = pic.width, py0 = pic.height, px1 = -1, py1 = -1;
            for (int j = 0; j < pic.height; j++)
                for (int i = 0; i < pic.width; i++)
                    if (pic.pixels[size_t(j) * size_t(pic.width) + size_t(i)] != 0)
                    {
                        px0 = std::min(px0, i); px1 = std::max(px1, i); py0 = std::min(py0, j); py1 = std::max(py1, j);
                    }
            if (px1 >= 0 && !at.empty())
            {
                a.hasOutline = true;
                a.outL = bx0 - (ox + px0); a.outR = bx1 - (ox + px1 + 1);
                a.outT = by0 - (oy + py0); a.outB = by1 - (oy + py1 + 1);
            }
        }
        for (const IobMesh::Face& f : mesh.faces)
            for (const IobMesh::Corner& c : f.c)
            {
                const std::array<double, 3>& v = at[k++];
                if (f.patch < 0) continue;     // (a box's or closing face: no place of its own in the picture)
                const double dx = v[0] - (ox + c.u), dy = kY * v[1] - kH * v[2] + top - (oy + c.v);
                sx += dx; sy += dy; sxx += dx * dx + dy * dy; n++;
                a.worst = std::max(a.worst, std::hypot(dx, dy));
            }
        a.corners = int(n);
        {
            size_t under = 0;
            for (const std::array<double, 3>& v : at) { const double d = double(WalkGround(float(v[0]), float(v[1]))) - v[2]; a.buried = std::max(a.buried, d); if (d >= 2.0) under++; }
            if (!at.empty()) a.buriedShare = double(under) / double(at.size());
        }
        if (n > 0)
        {
            a.meanX = sx / double(n); a.meanY = sy / double(n);
            a.shape = std::sqrt(std::max(0.0, sxx / double(n) - a.meanX * a.meanX - a.meanY * a.meanY));
        }
        return a;
    }

    void BattleMap::WalkOrderCheck() const
    {
        walk.orderChecked = true;
        walk.orderWrong.clear();
        // the battle's flat projection: screen x the world's, screen y kY y - kH z (from the map's top); and how near
        // a point is along its line of sight, kH y + kY z (larger nearer: the camera looks north and down)
        const double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
        const double top = land.TopY();
        struct Placed
        {
            size_t order = 0;           // its place in the battle's drawing order (objects: by key, the later on top)
            const ViewObject* o = nullptr;
            const IobMesh* mesh = nullptr;
            std::vector<std::array<double, 3>> at;
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;     // its mesh's screen box
            int px = 0, py = 0;                     // its picture's (0, 0) on screen
            bool picture = false;                   // its mesh's picture is the 2D one (a fit or a box)
        };
        std::vector<Placed> all;
        for (size_t i = 0; i < objects.size(); i++)
        {
            const ViewObject& o = objects[i];
            if (!o.model) continue;
            auto f = walk.iobMeshes.find(o.model);
            if (f == walk.iobMeshes.end() || !f->second.ok) continue;
            Placed p;
            p.order = i; p.o = &o; p.mesh = &f->second;
            WalkIobPlace(o, *p.mesh, p.at);
            if (p.at.empty()) continue;
            double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
            for (const auto& v : p.at)
            {
                const double sy = kY * v[1] - kH * v[2] + top;
                x0 = std::min(x0, v[0]); x1 = std::max(x1, v[0]); y0 = std::min(y0, sy); y1 = std::max(y1, sy);
            }
            p.x0 = int(std::floor(x0)); p.x1 = int(std::ceil(x1)); p.y0 = int(std::floor(y0)); p.y1 = int(std::ceil(y1));
            p.px = o.x - IsoObject::HalfWidth(o.model->model); p.py = o.y + IsoObject::OffsetY(o.model->model);
            auto s = walk.iobSource.find(o.model);
            p.picture = s != walk.iobSource.end() && (s->second.rfind("fit", 0) == 0 || s->second == "box");
            all.push_back(std::move(p));
        }
        auto nameOf = [&](const ViewObject& o) {
            for (const auto& [k, m] : models)
                if (&m == o.model)
                    if (const GType* g = res.FindGType(k & ~OtherModelKey)) return g->file;
            return std::string("?");
        };
        // a mesh's nearness over a rectangle of the screen (-inf where it doesn't reach)
        auto raster = [&](const Placed& p, int rx0, int ry0, int rw, int rh, std::vector<float>& buf) {
            buf.assign(size_t(rw) * size_t(rh), -1e30f);
            for (size_t i = 0; i + 2 < p.at.size(); i += 3)
            {
                double sx[3], sy[3], nz[3];
                for (int k = 0; k < 3; k++)
                {
                    const auto& v = p.at[i + size_t(k)];
                    sx[k] = v[0]; sy[k] = kY * v[1] - kH * v[2] + top; nz[k] = kH * v[1] + kY * v[2];
                }
                const double area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (std::abs(area) < 1e-9) continue;
                const int bx0 = std::max(rx0, int(std::floor(std::min({ sx[0], sx[1], sx[2] })))), bx1 = std::min(rx0 + rw - 1, int(std::ceil(std::max({ sx[0], sx[1], sx[2] }))));
                const int by0 = std::max(ry0, int(std::floor(std::min({ sy[0], sy[1], sy[2] })))), by1 = std::min(ry0 + rh - 1, int(std::ceil(std::max({ sy[0], sy[1], sy[2] }))));
                for (int y = by0; y <= by1; y++)
                    for (int x = bx0; x <= bx1; x++)
                    {
                        const double cx = x + 0.5, cy = y + 0.5;
                        const double w0 = ((sx[1] - cx) * (sy[2] - cy) - (sx[2] - cx) * (sy[1] - cy)) / area;
                        const double w1 = ((sx[2] - cx) * (sy[0] - cy) - (sx[0] - cx) * (sy[2] - cy)) / area;
                        const double w2 = 1.0 - w0 - w1;
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        float& d = buf[size_t(y - ry0) * size_t(rw) + size_t(x - rx0)];
                        d = std::max(d, float(w0 * nz[0] + w1 * nz[1] + w2 * nz[2]));
                    }
            }
        };
        auto drawn = [](const Placed& p, int x, int y) {
            if (!p.picture) return true;
            const IndexedImage& pic = p.mesh->picture;
            const int u = x - p.px, v = y - p.py;
            return u >= 0 && v >= 0 && u < pic.width && v < pic.height && pic.pixels[size_t(v) * size_t(pic.width) + size_t(u)] != 0;
        };
        struct Pair { size_t a, b; int wrong = 0, both = 0; double behindBy = 0; };
        std::vector<Pair> pairs;
        std::vector<float> da, db;
        for (size_t i = 0; i < all.size(); i++)
            for (size_t j = i + 1; j < all.size(); j++)
            {
                const Placed &A = all[i], &B = all[j];      // (B later in the battle's order: drawn over A there)
                const int rx0 = std::max(A.x0, B.x0), rx1 = std::min(A.x1, B.x1), ry0 = std::max(A.y0, B.y0), ry1 = std::min(A.y1, B.y1);
                if (rx0 > rx1 || ry0 > ry1) continue;
                const int rw = rx1 - rx0 + 1, rh = ry1 - ry0 + 1;
                raster(A, rx0, ry0, rw, rh, da);
                raster(B, rx0, ry0, rw, rh, db);
                Pair pr{ i, j };
                for (int y = 0; y < rh; y++)
                    for (int x = 0; x < rw; x++)
                    {
                        const float a = da[size_t(y) * size_t(rw) + size_t(x)], b = db[size_t(y) * size_t(rw) + size_t(x)];
                        if (a < -1e29f || b < -1e29f || !drawn(A, rx0 + x, ry0 + y) || !drawn(B, rx0 + x, ry0 + y)) continue;
                        pr.both++;
                        if (a > b + 1.0f)
                        {
                            pr.wrong++;
                            pr.behindBy += double(a - b);
                            walk.orderWrong.push_back({ rx0 + x, ry0 + y });
                        }
                    }
                if (pr.wrong > 0) pairs.push_back(pr);
            }
        std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) { return x.wrong > y.wrong; });
        size_t total = 0;
        for (const Pair& p : pairs) total += size_t(p.wrong);
        SDL_Log("Walk order: %zu buildings' meshes, %zu pairs whose meshes' depths alone would show them the other way round from the battle's (%zu pixels; drawn by the battle's order now)",
                all.size(), pairs.size(), total);
        for (size_t k = 0; k < pairs.size() && k < 40; k++)
        {
            const Pair& p = pairs[k];
            const Placed &A = all[p.a], &B = all[p.b];
            auto src = [&](const Placed& q) { auto s = walk.iobSource.find(q.o->model); return s != walk.iobSource.end() ? s->second : std::string("?"); };
            SDL_Log("Walk order: %d of %d pixels: %s (%s %d part %d, key %d, at %d,%d, %s) over %s (%s %d part %d, key %d, at %d,%d, %s) in 3D, nearer by %.1f",
                    p.wrong, p.both,
                    nameOf(*A.o).c_str(), A.o->prop >= 0 ? "prop" : "unit", A.o->prop >= 0 ? A.o->prop : A.o->unit, A.o->part, A.o->key, A.o->x, A.o->y, src(A).c_str(),
                    nameOf(*B.o).c_str(), B.o->prop >= 0 ? "prop" : "unit", B.o->prop >= 0 ? B.o->prop : B.o->unit, B.o->part, B.o->key, B.o->x, B.o->y, src(B).c_str(),
                    p.behindBy / double(p.wrong));
        }
    }

    void BattleMap::DrawWalkAlign(Canvas& canvas) const
    {
        if (!walk.orderChecked && !walk.iobMeshes.empty()) WalkOrderCheck();
        // (the owner: "use a compare picture to help alignments") WOWENGINE_WALK_ALIGN: over the battle's own view,
        // each building's 3D mesh (as the 3D view stands it) drawn in the battle's flat projection: where it fits
        // its picture the lines lie on the picture's edges. Green within 2 pixels on average, yellow within 6, red
        // past; a magenta line from the 2D object's point to where the 3D view stood its foot
        uint32_t* px = canvas.Pixels();
        const int W = canvas.Width(), H = canvas.Height();
        if (!px) return;
        auto line = [&](double x0, double y0, double x1, double y1, uint32_t col) {
            const double len = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
            if (len > 4000) return;
            const int steps = std::max(1, int(len));
            for (int s = 0; s <= steps; s++)
            {
                const int x = int(std::lround(x0 + (x1 - x0) * s / steps)), y = int(std::lround(y0 + (y1 - y0) * s / steps));
                if (x >= 0 && y >= 0 && x < W && y < H) px[size_t(y) * size_t(W) + size_t(x)] = col;
            }
        };
        const double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
        const double top = land.TopY();
        std::vector<std::array<double, 3>> at;
        for (const ViewObject& o : objects)
        {
            if (!o.model) continue;
            if (o.x - scrollX < -400 || o.x - scrollX > W + 400 || o.y - scrollY < -400 || o.y - scrollY > H + 600) continue;
            auto f = walk.iobMeshes.find(o.model);
            if (f == walk.iobMeshes.end() || !f->second.ok) continue;
            const IobMesh& mesh = f->second;
            const WalkAlignment a = WalkIobAlign(o, mesh);
            const double err = std::hypot(a.meanX, a.meanY);
            const uint32_t col = err < 2 ? 0xFF00FF00u : err < 6 ? 0xFFFFFF00u : 0xFFFF2020u;
            WalkIobPlace(o, mesh, at);
            for (size_t i = 0; i + 2 < at.size(); i += 3)
            {
                double sx[3], sy[3];
                for (int k = 0; k < 3; k++) { sx[k] = at[i + k][0] - scrollX; sy[k] = kY * at[i + k][1] - kH * at[i + k][2] + top - scrollY; }
                for (int k = 0; k < 3; k++) line(sx[k], sy[k], sx[(k + 1) % 3], sy[(k + 1) % 3], col);
            }
            const double ax = o.x - scrollX, ay = o.y - scrollY;
            line(ax - 4, ay, ax + 4, ay, 0xFFFF00FFu); line(ax, ay - 4, ax, ay + 4, 0xFFFF00FFu);
            line(ax, ay, ax + a.footX, ay + a.footY, 0xFFFF00FFu);
        }
        // the points the 3D view shows the other way round from the battle's (WalkOrderCheck): cyan
        for (const auto& [x, y] : walk.orderWrong)
        {
            const int sx = x - scrollX, sy = y - scrollY;
            if (sx >= 0 && sy >= 0 && sx < W && sy < H) px[size_t(sy) * size_t(W) + size_t(sx)] = 0xFF00FFFFu;
        }
    }

    bool BattleMap::WalkIob(const ViewObject& o)
    {
        const IobMesh* mesh = WalkIobMesh(o.model);
        if (!mesh || !mesh->ok) return false;
        const ShadeTable* shade = ShadeFor(o);
        if (!shade || shade->Levels() <= 0) return false;
        auto lv = walk.levels.find(shade);
        if (lv == walk.levels.end())
        {
            std::vector<const uint32_t*> l;
            for (int k = 0; k < shade->Levels(); k++) l.push_back(shade->Level(k));
            lv = walk.levels.emplace(shade, std::move(l)).first;
        }
        if (std::getenv("WOWENGINE_WALK_ALIGN") && walk.alignLogged.insert({ o.model, o.x, o.y }).second)
        {
            const WalkAlignment a = WalkIobAlign(o, *mesh);
            int key = -1;
            for (const auto& [k, m] : models) if (&m == o.model) { key = k; break; }
            const GType* gt = key >= 0 ? res.FindGType(key & ~OtherModelKey) : nullptr;
            auto src = walk.iobSource.find(o.model);
            SDL_Log("Walk align: %-12s %s %d part %d at %d,%d (%s): off %.1f,%.1f px (foot %.1f,%.1f), shape %.1f, worst %.1f, %d corners; outline L %.1f T %.1f R %.1f B %.1f; buried %.1f (%.0f%% of corners); 3D foot - true %s%.0f,%.0f,%.0f at height %.0f",
                    gt ? gt->file.c_str() : "?", o.prop >= 0 ? "prop" : "unit", o.prop >= 0 ? o.prop : o.unit, o.part, o.x, o.y,
                    src != walk.iobSource.end() ? src->second.c_str() : "?", a.meanX, a.meanY, a.footX, a.footY, a.shape, a.worst, a.corners,
                    a.outL, a.outT, a.outR, a.outB, a.buried, a.buriedShare * 100.0, a.hasTrue ? "" : "(none) ", a.trueDX, a.trueDY, a.trueDZ, a.trueZ);
        }
        const r3d::Order order = WalkOrderOf(o);
        // its levels as the battle lights it: its fog level and the two nearest of the battle's lights
        std::vector<uint8_t> litLevels;
        const std::vector<uint8_t>& isoLevels = IsoLit(o, walk.faceLights, litLevels);
        // a replacement's faces lit as the game lights a patch (IsoObject::BaseLights), from their own slope
        const double scale = double(float(std::min(255, int(255.0 * double(sun.shade)))));
        auto slopeLight = [&](const IobMesh::Face& f) {
            const auto &a = f.c[0], &b = f.c[1], &c = f.c[2];
            const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            // (OBJ's winding, its y up turned to our z up: the other hand)
            double nx = -(uy * vz - uz * vy), ny = -(uz * vx - ux * vz), nz = -(ux * vy - uy * vx);
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len <= 0) return 8.0;
            nx *= 127.0 / len; ny *= 127.0 / len; nz *= 127.0 / len;
            const int v = int(Landscape::SlopeLight(int(nx), int(ny), int(nz), sun.strength, sun.ambient, sun) * scale);
            const uint8_t bb = uint8_t(std::clamp(v, 0, 255));
            return double(std::max<uint8_t>(levels.size() == 256 ? levels[bb] : uint8_t(bb >> 2), 8));
        };
        if (static const bool lightsCheck = std::getenv("WOWENGINE_WALK_LIGHTS") != nullptr; lightsCheck)
        {
            // (diagnostic) each picture pixel's light as the battle draws it (its last patch's, the mean of its three)
            // against the 3D face in front there seen the battle's way (nearness kH y + kY z), once a model
            static std::set<const void*> told;
            if (told.insert(o.model).second)
            {
                const std::vector<int> owner = IobPictureOwners(o.model->model, *mesh);
                const int pw = mesh->picture.width, ph = mesh->picture.height;
                std::vector<double> nearest(owner.size(), -1e18), light3(owner.size(), -1.0);
                std::vector<int> faceOf(owner.size(), -1);
                constexpr double kY = 1.0 + double(int32_t(0xB4B10D5Du)) / 4294967296.0, kH = double(0x2C3E63FB) / 4294967296.0 * 4.0;
                auto patchLight = [&](int pi) {
                    double sum = 0;
                    for (int k = 0; k < 3; k++) { const size_t li = size_t(pi) * 3 + size_t(k); sum += li < isoLevels.size() ? isoLevels[li] : 32.0; }
                    return sum / 3.0;
                };
                for (size_t fi = 0; fi < mesh->faces.size(); fi++)
                {
                    const IobMesh::Face& f = mesh->faces[fi];
                    // (a box's: the picture as the battle lit it, -2)
                    const double fl = f.patch < 0 ? (mesh->box ? -2.0 : slopeLight(f)) : patchLight(f.patch);
                    const auto &a = f.c[0], &b = f.c[1], &c = f.c[2];
                    const double area = (b.u - a.u) * (c.v - a.v) - (b.v - a.v) * (c.u - a.u);
                    if (std::abs(area) < 1e-9) continue;
                    const int x0 = std::max(0, int(std::floor(std::min({ a.u, b.u, c.u })))), x1 = std::min(pw - 1, int(std::ceil(std::max({ a.u, b.u, c.u }))));
                    const int y0 = std::max(0, int(std::floor(std::min({ a.v, b.v, c.v })))), y1 = std::min(ph - 1, int(std::ceil(std::max({ a.v, b.v, c.v }))));
                    for (int y = y0; y <= y1; y++)
                        for (int x = x0; x <= x1; x++)
                        {
                            const double qx = x + 0.5, qy = y + 0.5;
                            const double wa = ((b.u - qx) * (c.v - qy) - (b.v - qy) * (c.u - qx)) / area;
                            const double wb = ((c.u - qx) * (a.v - qy) - (c.v - qy) * (a.u - qx)) / area;
                            const double wc = 1 - wa - wb;
                            if (wa < -1e-6 || wb < -1e-6 || wc < -1e-6) continue;
                            const double n = kH * (wa * a.y + wb * b.y + wc * c.y) + kY * (wa * a.z + wb * b.z + wc * c.z);
                            const size_t at = size_t(y) * size_t(pw) + size_t(x);
                            if (n > nearest[at]) { nearest[at] = n; light3[at] = fl; faceOf[at] = f.patch; }
                        }
                }
                int count = 0, brighter = 0, darker = 0, otherPatch = 0;
                double diff = 0, brightRows = 0;
                int brightTop = ph, brightBottom = -1;
                for (int y = 0; y < ph; y++)
                    for (int x = 0; x < pw; x++)
                    {
                        const size_t at = size_t(y) * size_t(pw) + size_t(x);
                        if (owner[at] < 0 || light3[at] == -1.0) continue;
                        const double l2 = patchLight(owner[at]), d = (light3[at] == -2.0 ? l2 : light3[at]) - l2;
                        count++; diff += std::abs(d);
                        if (faceOf[at] >= 0 && faceOf[at] != owner[at]) otherPatch++;
                        if (d > 4) { brighter++; brightRows += y; brightTop = std::min(brightTop, y); brightBottom = std::max(brightBottom, y); }
                        if (d < -4) darker++;
                    }
                int key = -1;
                for (const auto& [k, m] : models) if (&m == o.model) { key = k; break; }
                const GType* gt = key >= 0 ? res.FindGType(key & ~OtherModelKey) : nullptr;
                auto src = walk.iobSource.find(o.model);
                SDL_Log("Walk lights: %-12s (%s): %d pixels, mean |3D - 2D| %.1f levels; 3D brighter by 4+ on %.0f%% (rows %d-%d of %d, mean %.0f%% down), darker on %.0f%%; another patch's face in front on %.0f%%",
                        gt ? gt->file.c_str() : "?", src != walk.iobSource.end() ? src->second.c_str() : "?", count, count ? diff / count : 0.0,
                        count ? 100.0 * brighter / count : 0.0, brightTop, brightBottom, ph, brighter ? 100.0 * brightRows / brighter / ph : 0.0,
                        count ? 100.0 * darker / count : 0.0, count ? 100.0 * otherPatch / count : 0.0);
            }
        }
        // (a box: lit as the battle drew its picture)
        const std::vector<uint32_t>* lit = mesh->box ? WalkLitPicture(o, *mesh, *shade, isoLevels) : nullptr;
        // the corners where they stand (WalkIobPlace: on the object's world point, the foot taken to the ground)
        std::vector<std::array<double, 3>> placed;
        WalkIobPlace(o, *mesh, placed);
        size_t at = 0;
        const size_t firstFace = walk.faces.size();
        const std::vector<uint8_t>* big = setup.smooth3D > 0 && o.prop < 0 && !lit
            ? WalkBig(mesh->picture.pixels.data(), mesh->picture.pixels.size(), mesh->picture.width, *shade) : nullptr;
        for (const IobMesh::Face& f : mesh->faces)
        {
            Walk::ModelFace m;
            m.tex.px = mesh->picture.pixels.data();
            m.tex.size = mesh->picture.pixels.size();
            m.tex.width = mesh->picture.width;
            m.tex.wrap = false;
            m.tex.levels = lv->second.data();
            m.tex.levelCount = int(lv->second.size());
            m.tex.masked = true;
            double u0 = 1e9, v0 = 1e9, u1 = -1e9, v1 = -1e9;
            const double flatLight = f.patch < 0 ? slopeLight(f) : 0;
            for (int k = 0; k < 3; k++)
            {
                const IobMesh::Corner& c = f.c[size_t(k)];
                const std::array<double, 3>& p = placed[at++];
                m.v[k].x = p[0]; m.v[k].y = p[1]; m.v[k].z = p[2];
                m.v[k].u = c.u; m.v[k].v = c.v;
                const size_t li = size_t(f.patch) * 3 + size_t(k);
                m.v[k].light = 4.0 * (f.patch >= 0 ? (li < isoLevels.size() ? double(isoLevels[li]) : 32.0) : flatLight);
                u0 = std::min(u0, c.u); u1 = std::max(u1, c.u); v0 = std::min(v0, c.v); v1 = std::max(v1, c.v);
            }
            // (round 548) the closing faces behind the picture's own where they meet
            m.kind = f.patch < 0 ? 3 : 0;
            const int pw = mesh->picture.width, ph = mesh->picture.height;
            m.tex.u0 = std::clamp(int(std::floor(u0)), 0, pw - 1); m.tex.u1 = std::clamp(int(std::ceil(u1)) - 1, m.tex.u0, pw - 1);
            m.tex.v0 = std::clamp(int(std::floor(v0)), 0, ph - 1); m.tex.v1 = std::clamp(int(std::ceil(v1)) - 1, m.tex.v0, ph - 1);
            m.order = order; m.ordered = true;
            if (lit) { m.lit = lit; m.litW = pw; m.litH = ph; }
            if (big) WalkUseBig(m, *big);
            walk.faces.push_back(m);
        }
        WalkSmooth(firstFace);
        return true;
    }

    // (the owner: "when tessellation is on can the unit textures also be pre upscaled using scalefx and cached")
    const std::vector<uint8_t>* BattleMap::WalkBig(const uint8_t* px, size_t size, int width, const ShadeTable& shade)
    {
        // (a WOF's picture runs on to the end of its file: the 256 rows its points can reach)
        const int rows = width > 0 ? int(std::min<size_t>(size / size_t(width), 256)) : 0;
        if (!px || rows <= 0) return nullptr;
        std::vector<uint8_t>& big = walk.bigPictures[px];
        if (big.size() != size_t(width) * size_t(rows) * ScaleFx::Scale * ScaleFx::Scale)
            big = ScaleIndexed(px, width, rows, shade.Level(shade.Levels() / 2));
        return &big;
    }

    void BattleMap::WalkUseBig(Walk::ModelFace& m, const std::vector<uint8_t>& big)
    {
        constexpr int By = ScaleFx::Scale;
        m.tex.px = big.data();
        m.tex.size = big.size();
        m.tex.width *= By;
        m.tex.wrap = false;
        m.tex.u0 *= By; m.tex.v0 *= By;
        m.tex.u1 = m.tex.u1 * By + By - 1; m.tex.v1 = m.tex.v1 * By + By - 1;
        for (r3d::Vertex& v : m.v) { v.u *= By; v.v *= By; }
    }

    void BattleMap::WalkSmooth(size_t first)
    {
        if (setup.smooth3D <= 0 || first >= walk.faces.size()) return;
        std::vector<smooth3d::Triangle> tris(walk.faces.size() - first);
        for (size_t i = 0; i < tris.size(); i++)
            for (int k = 0; k < 3; k++)
            {
                const r3d::Vertex& v = walk.faces[first + i].v[k];
                tris[i][size_t(k)] = { v.x, v.y, v.z };
            }
        std::vector<smooth3d::Patch> patches;
        if (!smooth3d::BuildKept(tris, patches, std::clamp(double(setup.smoothAngle3D), smooth3d::CreaseDegrees, smooth3d::CreaseMost))) return;
        const std::vector<Walk::ModelFace> whole(walk.faces.begin() + std::ptrdiff_t(first), walk.faces.end());
        walk.faces.resize(first);
        // every face of a rounded object split alike, the straight ones too, so their edges' points match
        const std::vector<smooth3d::Bary> split = smooth3d::Split(1 + setup.smooth3D);
        for (size_t i = 0; i < whole.size(); i++)
            for (size_t s = 0; s < split.size(); s++)
            {
                Walk::ModelFace m = whole[i];
                // (a WOF face's id has bits 8-15 free: each part of it its own, to be found again next update)
                if (m.id >= 0) m.id |= int(s) << 8;
                for (int k = 0; k < 3; k++)
                {
                    const std::array<double, 3>& b = split[s][size_t(k)];
                    const smooth3d::Point p = patches[i].At(b[0], b[1], b[2]);
                    const r3d::Vertex* v = whole[i].v;
                    m.v[k] = { p[0], p[1], p[2], b[0] * v[0].u + b[1] * v[1].u + b[2] * v[2].u, b[0] * v[0].v + b[1] * v[1].v + b[2] * v[2].v,
                               b[0] * v[0].light + b[1] * v[1].light + b[2] * v[2].light };
                }
                walk.faces.push_back(m);
            }
    }

    void BattleMap::WalkStep(int forward, int side, int turn, int rise, int look)
    {
        if (walk.orbit)
        {
            // (round 544) from above: forward and side pan, turn goes round, rise tilts, look comes closer
            walk.angle = std::fmod(walk.angle + float(turn) * 5.0f + 360.0f, 360.0f);
            if (rise != 0) OrbitTilt(float(rise) * 3.0f, walk.fx, walk.fy, OrbitZ());     // (round the point looked at)
            walk.dist *= look > 0 ? std::pow(0.9f, float(look)) : std::pow(1.0f / 0.9f, float(-look));
            OrbitPan(float(forward), float(side));
            return;
        }
        const double a = double(walk.angle) * Pi / 180.0;
        walk.x += float((std::cos(a) * forward - std::sin(a) * side) * 24.0);
        walk.y += float((std::sin(a) * forward + std::cos(a) * side) * 24.0);
        walk.angle = std::fmod(walk.angle + float(turn) * 5.0f + 360.0f, 360.0f);
        walk.eye = std::clamp(walk.eye + float(rise) * 16.0f, 8.0f, 4000.0f);
        walk.pitch = std::clamp(walk.pitch + float(look) * 12.0f, -400.0f, 400.0f);
        const float w = float(walk.texW * Walk::Step), h = float(walk.texH * Walk::Step);
        walk.x = std::clamp(walk.x, 0.0f, std::max(0.0f, w - 1));
        walk.y = std::clamp(walk.y, 0.0f, std::max(0.0f, h - 1));
    }

    void BattleMap::WalkUpdate()
    {
        // (the owner: the tilt pivot "locked until the middle mouse button is released") the turn's pivot let go as
        // soon as the button is up (a mouse move with it up was what let go of it: pressed again before a move, the
        // last turn's pivot was kept)
        if (walk.turning && !(SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_MMASK) && !std::getenv("WOWENGINE_WALK_MIDDLE_HELD"))
            walk.turning = false;
        // (step 2) the camera as it is before this update, for the frames drawn between it and the next
        if (walk.lastW > 0)
        {
            walk.prevPose = ViewPose(walk.lastW, walk.lastH);
            walk.prevPoseValid = true;
        }
        // (round 547) a glide plays out, the keys left till it ends; leaving, the battle back at the view's point
        if (walk.glideLeft > 0)
        {
            if (--walk.glideLeft > 0 || !walk.leaving) return;
            walk.leaving = false;
            walk.on = false; walk.fly = false; walk.orbit = false;
            const int x = int(walk.entryX), y = int(walk.entryY);
            ScrollTo(x - viewW / 2, land.ProjectY(y, land.HeightAt(x, y)) - viewH / 2);
            SDL_Log("Walk about: back to the battle, round %d,%d", x, y);
            walk.running = walk.watching = false; walk.ride = -1;
            return;
        }
        // (round 548) the battle running: the view made again from where it's got to; watching, the camera moves itself
        if (walk.running)
        {
            // (step 2) through the GPU's window: every `every` updates, so it fits the frames (WalkRefresh times it)
            if (!WalkLive()) { walk.every = 1; WalkRefresh(); }
            else if (++walk.since >= walk.every) WalkRefresh();
            else WalkShade(false);      // (the lights on the ground each update: they move with their units)
        }
        if (walk.watching && walk.orbit) WalkWatch();
        // (round 632) a game key held, or the key [Keys] gives its walk about action
        auto held = [&](int k) {
            if (setup.walkKeyHeld) return setup.walkKeyHeld(k);
            const bool* down = SDL_GetKeyboardState(nullptr);
            const SDL_Scancode sc = SDL_GetScancodeFromKey(SDL_Keycode(k), nullptr);
            return down && sc != SDL_SCANCODE_UNKNOWN && down[sc];
        };
        if (walk.ride >= 0)
        {
            WalkRideUpdate();
            WalkRideAim();          // (round 550) the placement tool at the sight
            // held keys: the drive given again every 10 updates while Up / W is down, the view turned smoothly
            if (const bool* keys = SDL_GetKeyboardState(nullptr); keys && walk.ride >= 0)
            {
                const float turn = (held(SDLK_RIGHT) || held(SDLK_D) ? 1.0f : 0.0f) - (held(SDLK_LEFT) || held(SDLK_A) ? 1.0f : 0.0f);
                walk.angle = std::fmod(walk.angle + turn * 2.5f + 360.0f, 360.0f);
                if (walk.rideTick > 0) walk.rideTick--;
                if ((held(SDLK_UP) || held(SDLK_W)) && walk.rideTick == 0) WalkRideKey(1, 0, false);
            }
            return;
        }
        // held keys move smoothly with a window to read them from (a script's keys come one at a time to OnKey)
        if (const bool* keys = SDL_GetKeyboardState(nullptr); keys && walk.orbit)
        {
            const bool fast = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
            const bool ctrl = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
            // (the owner: "the edge scroll speed seems really slow") the pans in the battle's own screen pixels an
            // update, a pixel the world unit the battle's view shows there, so at any distance the ground moves
            // across the picture as fast as the 2D view's does (OrbitPan's step is dist / 700 x 24 world units)
            const float perPixel = 700.0f / (24.0f * float(std::max(1.0, OriginalDist())));
            const float s = (fast ? 72.0f : 24.0f) * perPixel;
            float f = 0, side = 0, turn = 0, tilt = 0, zoom = 0;
            // (the owner: "No mouse edge scrolling") the mouse at the picture's edge pans as the battle's view scrolls
            // (the edge the battle's: 32 pixels windowed, [Screen] "Scroll Border" full screen), quicker further out
            // from the middle, not while a popup's open, a box is dragged or the window hasn't the mouse; as fast as
            // the battle's (0x484DF0: the mouse's distance from the middle over half the width / 40, a pixel each)
            // (MODERN, the map edit panel: not over it, at the window's right edge)
            if (walk.running && walk.mousePx >= 0 && popup.empty() && !walk.boxing && !walk.turning && SDL_GetMouseFocus() && walk.lastW > 0 && walk.lastH > 0 &&
                !(mapEdit.on && setup.editor && MapEditRect().Contains(walk.rawHx, walk.rawHy)))
            {
                const int margin = Screen::windowed ? 32 : Screen::scrollBorder, W = walk.lastW, H = walk.lastH;
                const int mx = walk.mousePx, my = walk.mousePy;
                if (mx <= margin || mx >= W - 1 - margin || my <= margin || my >= H - 1 - margin)
                {
                    const float div = std::max(1.0f, float(W / 2) / 40.0f);
                    side += float(mx - W / 2) / div * perPixel;
                    f -= float(my - H / 2) / div * perPixel;
                }
            }
            if (held(SDLK_UP)) (ctrl ? tilt : f) += ctrl ? 0.4f : s;
            if (held(SDLK_DOWN)) (ctrl ? tilt : f) -= ctrl ? 0.4f : s;
            if (held(SDLK_W)) f += s;
            if (held(SDLK_S)) f -= s;
            if (held(SDLK_LEFT)) (ctrl ? turn : side) -= ctrl ? 0.4f : s;
            if (held(SDLK_RIGHT)) (ctrl ? turn : side) += ctrl ? 0.4f : s;
            if (held(SDLK_A)) side -= s;
            if (held(SDLK_D)) side += s;
            if (held(SDLK_Q)) turn -= 0.4f;
            if (held(SDLK_E)) turn += 0.4f;
            if (held(SDLK_PAGEUP)) zoom += 0.15f;
            if (held(SDLK_PAGEDOWN)) zoom -= 0.15f;
            if (f != 0 || side != 0 || turn != 0 || tilt != 0 || zoom != 0)
            {
                walk.angle = std::fmod(walk.angle + turn * 5.0f + 360.0f, 360.0f);
                if (tilt != 0) OrbitTilt(tilt * 3.0f, walk.fx, walk.fy, OrbitZ());     // (round the point looked at)
                walk.dist *= std::pow(0.9f, zoom);
                OrbitPan(f, side);
            }
            return;
        }
        if (const bool* keys = SDL_GetKeyboardState(nullptr))
        {
            const bool fast = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;      // (round 633: the mod state, so a key moved to Shift counts)
            const float s = fast ? 0.6f : 0.15f;
            float f = 0, side = 0, turn = 0, rise = 0;
            if (held(SDLK_UP) || held(SDLK_W)) f += s;
            if (held(SDLK_DOWN) || held(SDLK_S)) f -= s;
            if (held(SDLK_A)) side -= s;
            if (held(SDLK_D)) side += s;
            if (held(SDLK_LEFT)) turn -= 0.4f;
            if (held(SDLK_RIGHT)) turn += 0.4f;
            if (held(SDLK_PAGEUP)) rise += s;
            if (held(SDLK_PAGEDOWN)) rise -= s;
            if (f != 0 || side != 0 || turn != 0 || rise != 0)
            {
                const double a = double(walk.angle) * Pi / 180.0;
                walk.x += float((std::cos(a) * f - std::sin(a) * side) * 24.0);
                walk.y += float((std::sin(a) * f + std::cos(a) * side) * 24.0);
                walk.angle = std::fmod(walk.angle + turn * 5.0f + 360.0f, 360.0f);
                walk.eye = std::clamp(walk.eye + rise * 16.0f, 8.0f, 4000.0f);
            }
        }
        // flying: on and round, a slow circle (for a film: --frames records each update's picture)
        if (walk.fly)
        {
            const double a = double(walk.angle) * Pi / 180.0;
            walk.x += float(std::cos(a) * 3.0);
            walk.y += float(std::sin(a) * 3.0);
            walk.angle = std::fmod(walk.angle + 0.25f, 360.0f);
        }
        const float w = float(walk.texW * Walk::Step), h = float(walk.texH * Walk::Step);
        walk.x = std::clamp(walk.x, 0.0f, std::max(0.0f, w - 1));
        walk.y = std::clamp(walk.y, 0.0f, std::max(0.0f, h - 1));
    }

    void BattleMap::DrawWalk(Canvas& canvas) const
    {
        if (setup.walkDrawing >= 1) { DrawWalk3D(canvas); return; }
        uint32_t* px = canvas.Pixels();
        const int W = canvas.Width(), H = canvas.Height();
        if (walk.texW <= 0 || walk.texH <= 0) { canvas.Clear(0); return; }
        // the sky (and the far ground fading into it): black, as the GPU drawing's (WalkSky)
        uint32_t skyTop = 0, haze = 0;
        WalkSky(skyTop, haze);
        float horizon = float(H) * 0.5f + walk.pitch * float(H) / 480.0f;
        const float focalH = float(W) * 0.5f / float(std::tan(70.0 * Pi / 180.0 * 0.5));
        if (walk.orbit)
        {
            // (round 544) the point looked at in the middle: the horizon as far above it as the eye is over it
            const int i = std::clamp(int(walk.fx) / Walk::Step, 0, walk.texW - 1), j = std::clamp(int(walk.fy) / Walk::Step, 0, walk.texH - 1);
            const int ci = std::clamp(int(walk.x) / Walk::Step, 0, walk.texW - 1), cj = std::clamp(int(walk.y) / Walk::Step, 0, walk.texH - 1);
            const float camZ = float(walk.height[size_t(cj) * size_t(walk.texW) + size_t(ci)]) + walk.eye;
            const float fz = float(walk.height[size_t(j) * size_t(walk.texW) + size_t(i)]);
            horizon = float(H) * 0.5f - (camZ - fz) * focalH / std::max(1.0f, walk.dist);
        }
        for (int y = 0; y < H; y++)
        {
            const float t = horizon <= 0 ? 1.0f : std::clamp(float(y) / horizon, 0.0f, 1.0f);
            const uint32_t c = Mix(skyTop, haze, t);
            std::fill_n(px + size_t(y) * size_t(W), W, c);
        }
        const int step = Walk::Step;
        auto groundHeight = [&](float x, float y) {
            const int i = std::clamp(int(x) / step, 0, walk.texW - 1), j = std::clamp(int(y) / step, 0, walk.texH - 1);
            return float(walk.height[size_t(j) * size_t(walk.texW) + size_t(i)]);
        };
        const float camZ = groundHeight(walk.x, walk.y) + walk.eye;
        const double fov = 70.0 * Pi / 180.0;
        const float focal = float(W) * 0.5f / float(std::tan(fov * 0.5));
        const float maxDist = walk.orbit ? walk.dist + 3000.0f : 3000.0f;
        const double a0 = double(walk.angle) * Pi / 180.0;
        // (round 544) the rows of the column already drawn by something nearer: ground further back never paints
        // over a standing piece's lower part (from eye height it never got the chance; from above it would)
        std::vector<uint8_t> drawn(static_cast<size_t>(H));
        for (int c = 0; c < W; c++)
        {
            std::fill(drawn.begin(), drawn.end(), uint8_t(0));
            const double a = a0 + std::atan((double(c) - W * 0.5) / focal);
            // (the column's ray, its distance measured along the view so the land doesn't bow)
            const float dx = float(std::cos(a)), dy = float(std::sin(a));
            const float along = float(std::cos(a - a0));
            float yb = float(H);
            for (float d = 2.0f; d < maxDist && yb > 0; d += walk.orbit ? 1.5f : 1.0f + d * 0.006f)
            {
                const float x = walk.x + dx * d, y = walk.y + dy * d;
                if (x < 0 || y < 0 || x >= float(walk.texW * step) || y >= float(walk.texH * step)) continue;
                const size_t k = size_t(int(y) / step) * size_t(walk.texW) + size_t(int(x) / step);
                const float depth = d * along;
                const float scale = focal / depth;
                const float fogT = std::clamp((d - maxDist * 0.45f) / (maxDist * 0.55f), 0.0f, 1.0f);
                const float gh = float(walk.height[k]);
                const float yg = horizon + (camZ - gh) * scale;
                if (yg < yb)
                {
                    const uint32_t col = fogT > 0 ? Mix(walk.ground[k], haze, fogT) : walk.ground[k];
                    for (int y2 = std::max(0, int(yg)); y2 < int(yb); y2++)
                        if (!drawn[size_t(y2)]) { px[size_t(y2) * size_t(W) + size_t(c)] = col; drawn[size_t(y2)] = 1; }
                    yb = std::max(0.0f, yg);
                }
                const int32_t s = walk.spanAt[k];
                if (s < 0) continue;
                const WalkSpan& span = walk.spans[size_t(s)];
                const float top = float(span.base) + float(span.colours.size()) * HeightPerRow;
                const float yt = horizon + (camZ - top) * scale;
                if (yt >= yb) continue;
                for (int y2 = std::min(int(yb), H) - 1; y2 >= std::max(0, int(yt)); y2--)
                {
                    const float z = camZ - (float(y2) - horizon) / scale;
                    const int idx = int((z - float(span.base)) / HeightPerRow);
                    if (idx < 0 || idx >= int(span.colours.size())) continue;
                    const uint32_t col = span.colours[size_t(idx)];
                    if (col == 0 || drawn[size_t(y2)]) continue;     // (see-through: below this column's part of its piece)
                    px[size_t(y2) * size_t(W) + size_t(c)] = fogT > 0 ? Mix(col, haze, fogT) : col;
                    drawn[size_t(y2)] = 1;
                }
                // (the rows under a see-through stretch stay open for what's behind)
                int firstSolid = int(span.colours.size());
                for (int q = 0; q < int(span.colours.size()); q++) if (span.colours[size_t(q)] != 0) { firstSolid = q; break; }
                const float solidBase = float(span.base) + float(firstSolid) * HeightPerRow;
                const float ys = horizon + (camZ - solidBase) * scale;
                if (ys >= yb - 1) yb = std::max(0.0f, yt);
            }
        }
        // a small sight in the middle (on foot; from above, the middle of the screen)
        const int mx = W / 2, my = int(horizon);
        if (!walk.orbit)
        for (int k = -4; k <= 4; k++)
        {
            if (my >= 0 && my < H && mx + k >= 0 && mx + k < W) px[size_t(my) * size_t(W) + size_t(mx + k)] = 0xFFE0E0E0u;
            if (my + k >= 0 && my + k < H) px[size_t(my + k) * size_t(W) + size_t(mx)] = 0xFFE0E0E0u;
        }
    }
}

namespace wow
{
    // (round 545) the 3D drawing: the ground as triangles from its heights, its own picture on them; each standing
    // thing its own picture upright on its point, facing the camera; drawn at twice the size and averaged down
    void BattleMap::PaintWalk(r3d::Painter& target, const r3d::Camera& cam, const Walk::Pose& pose) const
    {
        const int step = Walk::Step;
        uint32_t skyTop = 0, skyHaze = 0;
        WalkSky(skyTop, skyHaze);
        target.Sky(cam, skyTop, skyHaze);
        // the ground: a vertex every 8 texels (16 world units), the picture's texel at each point
        const r3d::Texture ground = WalkGroundTexture();
        constexpr int Stride = 8;
        const double reach = std::hypot(cam.x - pose.tx, cam.y - pose.ty) + 3500.0;
        target.SetOrder(nullptr);       // (the ground's: by depth)
        for (int j = 0; j + Stride < walk.texH; j += Stride)
            for (int i = 0; i + Stride < walk.texW; i += Stride)
            {
                const double cx = (i + Stride / 2) * step, cy = (j + Stride / 2) * step;
                if (std::hypot(cx - cam.x, cy - cam.y) > reach) continue;
                auto vert = [&](int ii, int jj) {
                    r3d::Vertex v;
                    v.x = ii * step; v.y = jj * step;
                    v.z = walk.height[size_t(jj) * size_t(walk.texW) + size_t(ii)];
                    v.u = ii + 0.5; v.v = jj + 0.5;
                    return v;
                };
                const r3d::Vertex a = vert(i, j), b = vert(i + Stride, j), c = vert(i + Stride, j + Stride), d = vert(i, j + Stride);
                const r3d::Vertex t1[3] = { a, b, c }, t2[3] = { a, c, d };
                target.Triangle(cam, t1, &ground);
                target.Triangle(cam, t2, &ground);
            }
        auto modelFace = [&](const Walk::ModelFace& m) {
            if (m.lit)
            {
                const r3d::Texture t{ m.lit->data(), m.litW, m.litH, true, false, walk.missing && m.kind != 0 ? 0xFF30E040u : 0u };
                target.Triangle(cam, m.v, &t, 0xFF808080u, m.bias);
            }
            else if (walk.missing && m.kind != 0)
            {
                r3d::Indexed t = m.tex;
                t.tint = 0xFF30E040u;
                target.Triangle(cam, m.v, t, m.bias);
            }
            else target.Triangle(cam, m.v, m.tex, m.bias);
        };
        // the bridges, with the ground (no order: by depth)
        target.SetOrder(nullptr);
        for (const Walk::ModelFace& m : walk.faces)
            if (m.deck && std::hypot(m.v[0].x - cam.x, m.v[0].y - cam.y) <= reach) modelFace(m);
        // the shadows, darkening the ground under them once (before the objects, as the battle's are under them)
        for (const Walk::ShadowFace& sf : walk.shadowFaces)
            if (WalkShows(sf.unit) && std::hypot(sf.v[0].x - cam.x, sf.v[0].y - cam.y) <= reach) target.Shadow(cam, sf.v, sf.tex, Walk::ShadowBias);
        // (the owner: the nearer drawn over the further) the objects, each by its place in the battle's order
        auto orderOf = [](const Walk::Sprite& sp) { return sp.ordered ? sp.order : r3d::Order{ sp.x, sp.y, sp.x, sp.y, sp.z }; };
        // the standing things: upright on their point, square to the view, a picture's pixel a world unit
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        auto standing = [&](const Walk::Sprite& sp) {
            const r3d::Texture tex{ sp.px.data(), sp.w, sp.h, false, sp.half, walk.missing && !sp.half ? 0xFFFF2020u : 0u };
            auto corner = [&](double px, double py) {
                const double dx = px - sp.ax, dy = sp.ay - py;
                r3d::Vertex v;
                v.x = sp.x + r[0] * dx + u[0] * dy;
                v.y = sp.y + r[1] * dx + u[1] * dy;
                v.z = sp.z + r[2] * dx + u[2] * dy;
                v.u = px; v.v = py;
                return v;
            };
            const r3d::Vertex a = corner(0, 0), b = corner(sp.w, 0), c = corner(sp.w, sp.h), d = corner(0, sp.h);
            const r3d::Vertex t1[3] = { a, b, c }, t2[3] = { a, c, d };
            // (pulled toward the camera by what of it hangs below its point, so its foot isn't lost in the ground)
            const double bias = 24.0 + double(sp.h - sp.ay);
            const r3d::Order o = orderOf(sp);
            target.SetOrder(&o);
            target.Triangle(cam, t1, &tex, 0, bias);
            target.Triangle(cam, t2, &tex, 0, bias);
        };
        for (const Walk::Sprite& sp : walk.sprites)
            if (!sp.half && WalkShows(sp.unit) && std::hypot(double(sp.x) - cam.x, double(sp.y) - cam.y) <= reach)
            {
                if (!sp.crossed) { standing(sp); continue; }
                const r3d::Texture tex{ sp.px.data(), sp.w, sp.h, false, false, walk.missing ? 0xFFFF2020u : 0u };
                r3d::Vertex q[4][3];
                Walk::WalkCrossed(sp, q);
                const r3d::Order o = orderOf(sp);
                target.SetOrder(&o);
                for (const auto& t : q) target.Triangle(cam, t, &tex, 0, Walk::CrossedBias);
            }
        // (round 546) the machines and tripods: their models' faces, both sides
        for (const Walk::ModelFace& m : walk.faces)
        {
            if (m.deck || std::hypot(m.v[0].x - cam.x, m.v[0].y - cam.y) > reach) continue;
            if (!WalkShows(m.unit)) continue;
            const r3d::Order o = m.ordered ? m.order : r3d::Order{ float(m.v[0].x), float(m.v[0].y), float(m.v[0].x), float(m.v[0].y), float(m.v[0].z) };
            target.SetOrder(&o);
            modelFace(m);
        }
        // the laser fences' wires
        for (const Walk::Wire& w : walk.wires)
            if (std::hypot(double(w.ax) - cam.x, double(w.ay) - cam.y) <= reach) { target.SetOrder(&w.order); target.Triangle(cam, w.v, nullptr, w.colour); }
        // (round 548) the see-through effects last, half over what's drawn
        for (const Walk::Sprite& sp : walk.sprites)
            if (sp.half && std::hypot(double(sp.x) - cam.x, double(sp.y) - cam.y) <= reach) standing(sp);
        target.SetOrder(nullptr);
    }

    // (round 549: the one ridden, seen from inside, isn't drawn; round 587: Model = 1 draws it)
    bool BattleMap::WalkShows(int unit) const
    {
        return walk.ride < 0 || walk.rideThird || unit != walk.ride || walk.seat.model;
    }

    void BattleMap::DrawWalk3D(Canvas& canvas) const
    {
        uint32_t* out = canvas.Pixels();
        const int W = canvas.Width(), H = canvas.Height();
        if (walk.texW <= 0 || walk.texH <= 0) { canvas.Clear(0); return; }
        const bool gliding = walk.glideLeft > 0 && walk.glideTotal > 0;
        walk.lastW = W; walk.lastH = H;
        // (round 549) riding a Martian with the HUD's own sight: no cross
        const bool hudSight = walk.ride >= 0 && size_t(walk.ride) < units.size() && walk.hudSight > 0 &&
            (Own(units[size_t(walk.ride)].players) ? !setup.human : setup.human);
        auto sight = [&] {
            // (the owner: "theres a crosshair in the middle of the screen") from above the mouse is the pointer: no cross
            if (hudSight || walk.orbit) return;
            const int mx = W / 2, my = H / 2;
            for (int k = -4; k <= 4; k++)
            {
                if (mx + k >= 0 && mx + k < W) out[size_t(my) * size_t(W) + size_t(mx + k)] = 0xFFE0E0E0u;
                if (my + k >= 0 && my + k < H) out[size_t(my + k) * size_t(W) + size_t(mx)] = 0xFFE0E0E0u;
            }
        };
        // (V034-PLAN.md 4.3) through the GPU, when it's on and can
        // (WOWENGINE_WALK_SOFTWARE: in software however it's set, to compare the two)
        if (WalkGpuWanted())
            if (DrawWalkGpu(canvas, std::getenv("WOWENGINE_WALK_COMPARE") != nullptr))
            {
                sight();
                DrawWalkMarks(canvas);
                return;
            }
        const Walk::Pose pose = ViewPose(W, H);
        walk.lastPose = pose;
        r3d::Camera cam = PoseCamera(pose, W);
        // the picture kept while nothing moves
        const float key[7] = { float(cam.x), float(cam.y), float(cam.z), float(cam.yaw), float(cam.pitch), float(W), float(H) };
        if (walk.frame.size() == size_t(W) * size_t(H) && std::equal(key, key + 7, walk.frameKey))
        {
            std::copy(walk.frame.begin(), walk.frame.end(), out);
            sight();
            DrawWalkMarks(canvas);
            return;
        }
        const uint64_t started = SDL_GetTicksNS();
        r3d::Target target(W, H, gliding || walk.running ? 1 : 2);     // (the glide's and the running battle's frames quicker)
        PaintWalk(target, cam, pose);
        target.Resolve(out);
        walk.frame.assign(out, out + size_t(W) * size_t(H));
        std::copy(key, key + 7, walk.frameKey);
        // (how long a new picture takes: logged when WOWENGINE_WALK_TIME is set)
        if (std::getenv("WOWENGINE_WALK_TIME")) SDL_Log("Walk about: drawn in %.1f ms", double(SDL_GetTicksNS() - started) / 1e6);
        sight();
        DrawWalkMarks(canvas);
    }

    // (V034-PLAN.md 4.3, step 2) the 3D view through the GPU: the scene kept there in two layers, the ground and the
    // props (made again only when they change) and the units and effects (made again each update of the running
    // battle, with where each was at the update before); the camera each frame. With the window the GPU's, every
    // frame is drawn at the monitor's rate between the last two updates (gpu3d::frameAlpha) and shown under the
    // canvas, which has the Key colour where the view shows; else (a script's pictures, the comparison) drawn at the
    // last update and read back into the canvas
    bool BattleMap::DrawWalkGpu(Canvas& canvas, bool compare) const
    {
        gpu3d::Painter* gpu = gpu3d::Painter::Get();
        if (!gpu) return false;
        frametimes::Timer timed(frametimes::Scene3D);
        uint32_t* out = canvas.Pixels();
        const int W = canvas.Width(), H = canvas.Height();
        const uint64_t started = SDL_GetTicksNS();
        const bool under = walkUnderMenu;      // (a menu over the frame: into the picture, as a script's)
        walkUnderMenu = false;
        const bool live = gpu->Attached() && !compare && !under;
        const double alpha = live ? std::clamp(gpu3d::frameAlpha, 0.0, 1.0) : 1.0;
        // (step 2) the units between their last two remakings: `every` updates apart while the battle runs
        const double unitAlpha = !live || !walk.running ? 1.0 :     // (paused: where they stopped)
            std::clamp((double(walk.since) + alpha) / double(std::max(1, walk.every)), 0.0, 1.0);
        if (live && std::getenv("WOWENGINE_GPU_SHOTS"))
            SDL_Log("Walk about GPU: a frame, the camera %.2f and the units %.2f of the way between", alpha, unitAlpha);
        const Walk::Pose pose = ViewPose(W, H);
        walk.lastPose = pose;
        const Walk::Pose shown = live && walk.prevPoseValid ? BlendPose(walk.prevPose, pose, alpha) : pose;
        const r3d::Camera cam = PoseCamera(shown, W);
        const double reach = std::hypot(cam.x - shown.tx, cam.y - shown.ty) + 3500.0;
        using GP = gpu3d::Painter;

        auto standing = [&](GP::Layer layer, const Walk::Sprite& sp, const float* was) {
            const r3d::Texture tex{ sp.px.data(), sp.w, sp.h, false, sp.half, walk.missing && !sp.half ? 0xFFFF2020u : 0u };
            const double bias = 24.0 + double(sp.h - sp.ay);
            gpu->AddStanding(layer, sp.half ? GP::HalfGroup : GP::Solid, sp.x, sp.y, sp.z,
                             was ? was[0] : sp.x, was ? was[1] : sp.y, was ? was[2] : sp.z, tex, sp.ax, sp.ay, bias,
                             sp.ordered ? &sp.order : nullptr);
        };
        auto face = [&](GP::Layer layer, const Walk::ModelFace& m, const float* was) {
            r3d::Vertex prev[3];
            if (was)
                for (int k = 0; k < 3; k++) { prev[k] = m.v[k]; prev[k].x = was[k * 3]; prev[k].y = was[k * 3 + 1]; prev[k].z = was[k * 3 + 2]; }
            // (a bridge's: with the ground)
            const GP::Group group = m.deck ? GP::Solid : GP::Faces;
            const r3d::Order* order = m.ordered && !m.deck ? &m.order : nullptr;
            if (m.lit)
            {
                const r3d::Texture t{ m.lit->data(), m.litW, m.litH, true, false, walk.missing && m.kind != 0 ? 0xFF30E040u : 0u };
                gpu->Add(layer, group, m.v, was ? prev : nullptr, &t, m.bias, m.v[0].x, m.v[0].y, 0xFF808080u, order);
            }
            else if (walk.missing && m.kind != 0)
            {
                r3d::Indexed t = m.tex;
                t.tint = 0xFF30E040u;
                gpu->Add(layer, group, m.v, was ? prev : nullptr, t, m.bias, m.v[0].x, m.v[0].y, order);
            }
            else gpu->Add(layer, group, m.v, was ? prev : nullptr, m.tex, m.bias, m.v[0].x, m.v[0].y, order);
        };
        // what a layer's made from besides its generation: the "what's missing" tint, the unit ridden
        const uint64_t look = uint64_t(walk.missing) | uint64_t(walk.rideThird) << 1 | uint64_t(walk.seat.model) << 2 | uint64_t(uint32_t(walk.ride + 1)) << 3;
        const uint64_t staticKey = walk.gpuStaticGen * 0x9E3779B97F4A7C15ull ^ look;
        const uint64_t dynamicKey = walk.gpuDynamicGen * 0x9E3779B97F4A7C15ull ^ look ^ walk.gpuStaticGen << 40;
        if (!gpu->LayerCurrent(GP::Static, staticKey))
        {
            gpu->StartLayer(GP::Static, staticKey);
            const int step = Walk::Step;
            const r3d::Texture ground = WalkGroundTexture();
            constexpr int Stride = 8;
            // (a tile at a time, 32 x 32 cells: the painter draws only the tiles in view)
            constexpr int Tile = Stride * 32;
            for (int tj = 0; tj + Stride < walk.texH; tj += Tile)
            for (int ti = 0; ti + Stride < walk.texW; ti += Tile)
            for (int j = tj; j < tj + Tile && j + Stride < walk.texH; j += Stride)
                for (int i = ti; i < ti + Tile && i + Stride < walk.texW; i += Stride)
                {
                    auto vert = [&](int ii, int jj) {
                        r3d::Vertex v;
                        v.x = ii * step; v.y = jj * step;
                        v.z = walk.height[size_t(jj) * size_t(walk.texW) + size_t(ii)];
                        v.u = ii + 0.5; v.v = jj + 0.5;
                        return v;
                    };
                    const r3d::Vertex a = vert(i, j), b = vert(i + Stride, j), c = vert(i + Stride, j + Stride), d = vert(i, j + Stride);
                    const r3d::Vertex t1[3] = { a, b, c }, t2[3] = { a, c, d };
                    const double cx = (i + Stride / 2) * step, cy = (j + Stride / 2) * step;
                    gpu->Add(GP::Static, GP::Solid, t1, nullptr, &ground, 0, cx, cy);
                    gpu->Add(GP::Static, GP::Solid, t2, nullptr, &ground, 0, cx, cy);
                }
            for (size_t i = 0; i < walk.staticSprites && i < walk.sprites.size(); i++)
                if (walk.sprites[i].half || WalkShows(walk.sprites[i].unit))
                {
                    const Walk::Sprite& sp = walk.sprites[i];
                    if (!sp.crossed) { standing(GP::Static, sp, nullptr); continue; }
                    const r3d::Texture tex{ sp.px.data(), sp.w, sp.h, false, false, walk.missing ? 0xFFFF2020u : 0u };
                    r3d::Vertex q[4][3];
                    Walk::WalkCrossed(sp, q);
                    // (an object: its order its own, or its point's)
                    const r3d::Order own = sp.ordered ? sp.order : r3d::Order{ sp.x, sp.y, sp.x, sp.y, sp.z };
                    for (const auto& t : q) gpu->Add(GP::Static, GP::Solid, t, nullptr, &tex, Walk::CrossedBias, sp.x, sp.y, 0xFF808080u, &own);
                }
            for (size_t i = 0; i < walk.staticFaces && i < walk.faces.size(); i++)
                if (WalkShows(walk.faces[i].unit)) face(GP::Static, walk.faces[i], nullptr);
        }
        if (!gpu->LayerCurrent(GP::Dynamic, dynamicKey))
        {
            gpu->StartLayer(GP::Dynamic, dynamicKey);
            // (the upscaled unit pictures stay on the card from one making to the next)
            for (const auto& [from, big] : walk.bigPictures) gpu->Lasting(big.data(), big.size());
            // each unit's pictures and faces where they were at the update before, matched in order by its key (a unit whose
            // face count changed is drawn where it is; each effect by its serial)
            std::map<int64_t, std::vector<const Walk::Was*>> wasSprite, wasFace;
            for (const Walk::Was& w : walk.wasSprites) if (w.unit >= 0) wasSprite[w.unit].push_back(&w);
            for (const Walk::Was& w : walk.wasFaces) if (w.unit >= 0) wasFace[w.unit].push_back(&w);
            // (the owner: the flicker) a WOF's pieces come in the battle's depth order, which changes as the unit
            // turns: its faces are matched by which they are (ModelFace::id), not where they come
            std::unordered_map<int64_t, const Walk::Was*> wasById;
            for (const Walk::Was& w : walk.wasFaces) if (w.unit >= 0 && w.id >= 0) wasById[w.unit << 32 | uint32_t(w.id)] = &w;
            std::map<int64_t, size_t> faceCount, seen;
            for (size_t i = walk.staticFaces; i < walk.faces.size(); i++) faceCount[walk.faces[i].key]++;
            for (size_t i = walk.staticSprites; i < walk.sprites.size(); i++)
            {
                const Walk::Sprite& sp = walk.sprites[i];
                if (!sp.half && !WalkShows(sp.unit)) continue;
                const float* was = nullptr;
                if (sp.key >= 0)
                {
                    auto it = wasSprite.find(sp.key);
                    const size_t k = seen[sp.key]++;
                    if (it != wasSprite.end() && k < it->second.size()) was = it->second[k]->p;
                }
                standing(GP::Dynamic, sp, was);
            }
            seen.clear();
            for (size_t i = walk.staticFaces; i < walk.faces.size(); i++)
            {
                const Walk::ModelFace& m = walk.faces[i];
                const size_t k = seen[m.key]++;
                if (!WalkShows(m.unit)) continue;
                const float* was = nullptr;
                if (m.key >= 0 && m.id >= 0)
                {
                    if (auto it = wasById.find(m.key << 32 | uint32_t(m.id)); it != wasById.end()) was = it->second->p;
                }
                else if (m.key >= 0)
                {
                    auto it = wasFace.find(m.key);
                    if (it != wasFace.end() && it->second.size() == faceCount[m.key]) was = it->second[k]->p;
                }
                face(GP::Dynamic, m, was);
            }
            // the laser fences' wires (made again with the units: a post can go)
            for (const Walk::Wire& w : walk.wires) gpu->Add(GP::Dynamic, GP::Faces, w.v, nullptr, nullptr, 0, w.ax, w.ay, w.colour, &w.order);
            // the shadows, each unit's between where they were and are (matched in order while its count's the same)
            std::map<int64_t, std::vector<const Walk::Was*>> wasShadow;
            for (const Walk::Was& w : walk.wasShadows) if (w.unit >= 0) wasShadow[w.unit].push_back(&w);
            size_t shadowsMatched = 0;
            std::map<int64_t, size_t> shadowCount;
            for (const Walk::ShadowFace& sf : walk.shadowFaces) shadowCount[sf.key]++;
            seen.clear();
            for (const Walk::ShadowFace& sf : walk.shadowFaces)
            {
                const size_t k = seen[sf.key]++;
                if (!WalkShows(sf.unit)) continue;
                r3d::Vertex prev[3];
                bool had = false;
                if (auto it = wasShadow.find(sf.key); it != wasShadow.end() && it->second.size() == shadowCount[sf.key])
                {
                    const float* was = it->second[k]->p;
                    for (int c = 0; c < 3; c++) { prev[c] = sf.v[c]; prev[c].x = was[c * 3]; prev[c].y = was[c * 3 + 1]; prev[c].z = was[c * 3 + 2]; }
                    had = true;
                }
                gpu->AddShadow(GP::Dynamic, sf.v, had ? prev : nullptr, sf.tex, Walk::ShadowBias, sf.v[0].x, sf.v[0].y);
                shadowsMatched += had;
            }
            if (std::getenv("WOWENGINE_WALK_TIME") && live)
                SDL_Log("Walk about GPU: %zu of %zu shadow faces drawn between where they were and are", shadowsMatched, walk.shadowFaces.size());
        }
        const uint64_t made = SDL_GetTicksNS();
        if (walk.shadeSent != walk.shadeGen)
        {
            gpu->SetShade(walk.shade.data(), land.Width(), land.Height());
            walk.shadeSent = walk.shadeGen;
        }
        uint32_t skyTop = 0, skyHaze = 0;
        WalkSky(skyTop, skyHaze);
        gpu->SetView(cam, unitAlpha, cam.x, cam.y, reach, skyTop, skyHaze);
        // ("3D effects") the shells where the units are drawn: between the last two remakings while it runs
        timed.Next(frametimes::Effects3D);
        if (setup.effects3D > 0)
            WalkFxBuild(*gpu, live && walk.running ? std::max(0.0, double(walk.every) - alpha) : 0.0, shown.tx, shown.ty);
        // (drawn twice the size each way and averaged, to smooth the edges; past 1920 x 1080 at its own size, as that
        // would be 16 million pixels and more a frame)
        const int Super = int64_t(W) * H > 1920 * 1080 ? 1 : 2;
        timed.Next(frametimes::Commands3D);
        if (!gpu->Draw(W, H, Super)) return false;
        timed.Next(frametimes::Scene3D);
        if (live)
        {
            // the canvas shows the view where it has the Key; what's drawn over it (the marks, the HUD) covers it
            std::fill(out, out + size_t(W) * size_t(H), GP::Key);
            // (WOWENGINE_WALK_TIME) the frames a second, every 2 seconds or so
            if (std::getenv("WOWENGINE_WALK_TIME"))
            {
                static uint64_t since = 0;
                static int frames = 0;
                frames++;
                const uint64_t now = SDL_GetTicksNS();
                if (since == 0) since = now;
                else if (now - since > 2'000'000'000ull)
                {
                    SDL_Log("Walk about GPU: %.1f frames a second", frames / ((now - since) / 1e9));
                    since = now;
                    frames = 0;
                }
            }
            return true;
        }
        if (!gpu->ReadBack(out)) return false;
        if (std::getenv("WOWENGINE_WALK_TIME"))
            SDL_Log("Walk about: drawn through the GPU in %.1f ms (the scene made in %.1f ms)", double(SDL_GetTicksNS() - started) / 1e6, double(made - started) / 1e6);
        // (WOWENGINE_WALK_COMPARE) the software's picture too, the difference logged
        if (compare)
        {
            const uint64_t gpuDone = SDL_GetTicksNS();
            std::vector<uint32_t> soft(size_t(W) * size_t(H));
            r3d::Target target(W, H, Super);
            PaintWalk(target, cam, pose);
            target.Resolve(soft.data());
            double sum = 0;
            size_t off = 0;
            for (size_t i = 0; i < soft.size(); i++)
            {
                int worst = 0;
                for (int sh = 0; sh < 24; sh += 8)
                {
                    const int d = std::abs(int((soft[i] >> sh) & 255) - int((out[i] >> sh) & 255));
                    sum += d;
                    worst = std::max(worst, d);
                }
                off += worst > 24;
            }
            SDL_Log("Walk about GPU (%s): mean difference %.3f, %.3f%% of pixels off by more than 24; GPU %.1f ms, software %.1f ms",
                    gpu->Driver(), sum / (soft.size() * 3.0), 100.0 * double(off) / double(soft.size()),
                    double(gpuDone - started) / 1e6, double(SDL_GetTicksNS() - gpuDone) / 1e6);
            // (WOWENGINE_WALK_COMPARE=soft) the software's picture shown in place of the GPU's
            if (const char* e = std::getenv("WOWENGINE_WALK_COMPARE"); e && e[0] == 's') std::copy(soft.begin(), soft.end(), out);
        }
        return true;
    }

    // (round 364, the Colours menu's model page) the first started unit of `type` drawn as the battle draws it, cut
    // out of the ground: the view centred on it, drawn once with the ground alone and once with everything (as walk
    // about's capture), the w x h box round it keeping the pixels that differ (0 where nothing stands)
    bool BattleMap::CutOut(int type, int w, int h, std::vector<uint32_t>& out)
    {
        const Unit* found = nullptr;
        for (const Unit& u : units)
            if (u.type == type && u.started) { found = &u; break; }
        if (!found) return false;
        captureUnit = int(found - units.data());
        const bool ok = CaptureBox(int(found->x), int(found->y), w, h, out);
        captureUnit = -1;
        return ok;
    }

    bool BattleMap::CaptureBox(int ux, int uy, int w, int h, std::vector<uint32_t>& out)
    {
        const int keepX = scrollX, keepY = scrollY;
        const bool keepFog = fog.enabled;
        fog.enabled = false;
        capturing = true;
        const int sy = land.ProjectY(uy, land.HeightAt(ux, uy));
        const int tw = std::max({ 64, viewW, w + 32 }), th = std::max({ 64, viewH, h * 2 });
        scrollX = ux - tw / 2;
        scrollY = sy - th / 2;
        std::vector<uint32_t> bare(size_t(tw) * size_t(th)), full(bare.size());
        for (int pass = 0; pass < 2; pass++)
        {
            captureGroundOnly = pass == 0;
            Canvas c((pass == 0 ? bare : full).data(), tw, th, res);
            DrawLand(c);
        }
        capturing = captureGroundOnly = false;
        fog.enabled = keepFog;
        scrollX = keepX; scrollY = keepY;
        // the box: the object's point a little below the middle (buildings and machines rise above their point)
        out.assign(size_t(w) * size_t(h), 0);
        const int x0 = tw / 2 - w / 2, y0 = th / 2 - h * 2 / 3;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                const int px = x0 + x, py = y0 + y;
                if (px < 0 || py < 0 || px >= tw || py >= th) continue;
                const size_t at = size_t(py) * size_t(tw) + size_t(px);
                if (((full[at] ^ bare[at]) & 0xFFFFFF) != 0) out[size_t(y) * size_t(w) + size_t(x)] = full[at] | 0xFF000000u;
            }
        return true;
    }

    // (round 512, V034-PLAN.md 2.20, the owner: "for units that dont exist or have a proper icon ... say for example a
    // street lamp, could just render as icon + the street lamp") the scenery's picture for a made icon: set down where
    // the first started unit stands (its ground the battle's own, open), drawn alone, then taken away
    bool BattleMap::CutOutScenery(int type, int w, int h, std::vector<uint32_t>& out, int heading)
    {
        if (!setup.units || setup.units->find(type) == setup.units->end()) return false;
        const Unit* at = nullptr;
        for (const Unit& u : units)
            if (u.started) { at = &u; break; }
        PlacedObject o;
        o.type = type;
        o.x = at ? at->x : float(land.WorldWidth() / 2);
        o.y = at ? at->y : float((land.Height() * land.Cell() >> 16) / 2);
        o.roll = 100;                   // (no lamp's light: lights aren't drawn in a capture anyway)
        o.extra[0] = heading;           // (round 607) a railway station's heading, as the placement tool snapped it
        const size_t before = props.size();
        PlaceSceneryObject(o);
        if (props.size() == before) return false;
        RekeyViews();
        captureProps = int(before);
        const bool ok = CaptureBox(int(o.x), int(o.y), w, h, out);
        captureProps = -1;
        for (size_t i = before; i < props.size(); i++) if (props[i].alive) RemoveProp(i);
        bool any = false;
        for (uint32_t px : out) any |= px != 0;
        return ok && any;
    }
}
