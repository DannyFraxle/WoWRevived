// MODERN (round 545): see Raster3D.h.
#include "core/Raster3D.h"

#include <algorithm>
#include <cmath>

namespace wow::r3d
{
    namespace
    {
        constexpr double Pi = 3.14159265358979323846;
        double Focal(double fov, int width) { return width * 0.5 / std::tan(fov * Pi / 180.0 * 0.5); }
        uint32_t Lerp(uint32_t a, uint32_t b, double t)
        {
            auto ch = [&](int s) { return uint32_t(std::lround(double((a >> s) & 255) * (1 - t) + double((b >> s) & 255) * t)) & 255; };
            return 0xFF000000u | ch(16) << 16 | ch(8) << 8 | ch(0);
        }
        struct Cam { double x, y, z, u, v, l; };    // camera space: right, up, ahead; texture; light
    }

    void Camera::Axes(double r[3], double u[3], double f[3]) const
    {
        const double a = yaw * Pi / 180.0, p = pitch * Pi / 180.0;
        f[0] = std::cos(a) * std::cos(p); f[1] = std::sin(a) * std::cos(p); f[2] = -std::sin(p);
        r[0] = -std::sin(a); r[1] = std::cos(a); r[2] = 0;
        u[0] = std::cos(a) * std::sin(p); u[1] = std::sin(a) * std::sin(p); u[2] = std::cos(p);
    }

    bool Camera::Project(double wx, double wy, double wz, int w, int h, double& sx, double& sy, double& depth, double nearPlane) const
    {
        double r[3], u[3], f[3];
        Axes(r, u, f);
        const double d[3] = { wx - x, wy - y, wz - z };
        const double xc = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
        const double yc = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
        const double zc = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        depth = zc;
        if (zc < nearPlane) return false;
        const double focal = Focal(fov, w);
        sx = w * 0.5 + focal * xc / zc;
        sy = h * 0.5 - focal * yc / zc;
        return true;
    }

    Target::Target(int w_, int h_, int super_) : w(std::max(1, w_)), h(std::max(1, h_)), super(std::clamp(super_, 1, 4))
    {
        sw = w * super;
        sh = h * super;
        colour.assign(size_t(sw) * size_t(sh), 0xFF000000u);
        depth.assign(colour.size(), 0.0f);
        ordered.assign(colour.size(), 0.0f);
    }

    void Target::Clear(uint32_t c)
    {
        std::fill(colour.begin(), colour.end(), c);
        std::fill(depth.begin(), depth.end(), 0.0f);
        std::fill(ordered.begin(), ordered.end(), 0.0f);
        shadowed.assign(colour.size(), 0);
    }

    void Target::Sky(const Camera& cam, uint32_t top, uint32_t horizonColour)
    {
        const double horizon = sh * 0.5 - Focal(cam.fov, sw) * std::tan(cam.pitch * Pi / 180.0);
        for (int y = 0; y < sh; y++)
        {
            const double t = horizon <= 0 ? 1.0 : std::clamp(double(y) / horizon, 0.0, 1.0);
            std::fill_n(&colour[size_t(y) * size_t(sw)], sw, Lerp(top, horizonColour, t));
        }
        std::fill(depth.begin(), depth.end(), 0.0f);
        std::fill(ordered.begin(), ordered.end(), 0.0f);
        shadowed.assign(colour.size(), 0);
    }

    bool Sample(const Texture& t, double u, double v, uint32_t& out)
    {
        if (!t.px || t.w <= 0 || t.h <= 0) return false;
        const double fu = u - 0.5, fv = v - 0.5;
        const int x0 = int(std::floor(fu)), y0 = int(std::floor(fv));
        const double ax = fu - x0, ay = fv - y0;
        double acc[3] = { 0, 0, 0 }, cover = 0;
        for (int k = 0; k < 4; k++)
        {
            int x = x0 + (k & 1), y = y0 + (k >> 1);
            const double wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
            if (t.clampEdges) { x = std::clamp(x, 0, t.w - 1); y = std::clamp(y, 0, t.h - 1); }
            else if (x < 0 || y < 0 || x >= t.w || y >= t.h) continue;
            const uint32_t c = t.px[size_t(y) * size_t(t.w) + size_t(x)];
            if ((c >> 24) == 0) continue;
            acc[0] += wgt * double((c >> 16) & 255); acc[1] += wgt * double((c >> 8) & 255); acc[2] += wgt * double(c & 255);
            cover += wgt;
        }
        if (cover < 0.5) return false;
        const Shade f = t.shade ? ShadeAt(t, u, v) : Shade{};
        auto ch = [&](int c) { return uint32_t(std::lround(std::clamp(acc[c] / cover * f.gain[c] + f.add[c], 0.0, 255.0))); };
        out = 0xFF000000u | ch(0) << 16 | ch(1) << 8 | ch(2);
        return true;
    }

    bool Sample(const Indexed& t, double u, double v, double light, uint32_t& out)
    {
        if (!t.px || !t.levels || t.levelCount <= 0) return false;
        // the light's two levels and the blend between them
        const double lv = std::clamp(light / 4.0, 0.0, double(t.levelCount - 1));
        const int la = int(lv), lb = std::min(la + 1, t.levelCount - 1);
        const double lf = lv - la;
        const double fu = std::clamp(u - 0.5, double(t.u0), double(t.u1)), fv = std::clamp(v - 0.5, double(t.v0), double(t.v1));
        const int x0 = int(std::floor(fu)), y0 = int(std::floor(fv));
        const double ax = fu - x0, ay = fv - y0;
        double acc[3] = { 0, 0, 0 }, cover = 0;
        for (int k = 0; k < 4; k++)
        {
            int x = std::min(x0 + (k & 1), t.u1), y = std::min(y0 + (k >> 1), t.v1);
            if (t.wrap) { x &= 255; y &= 255; }
            else if (x < 0 || y < 0 || x >= t.width) continue;
            const double wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
            if (wgt <= 0) continue;
            const size_t at = size_t(y) * size_t(t.width) + size_t(x);
            if (at >= t.size) continue;
            const uint8_t texel = t.px[at];
            if (t.masked && texel == 0) continue;
            const uint32_t a = t.levels[la][texel], b = t.levels[lb][texel];
            for (int c = 0; c < 3; c++)
            {
                const int s = 16 - c * 8;
                acc[c] += wgt * (double((a >> s) & 255) * (1 - lf) + double((b >> s) & 255) * lf);
            }
            cover += wgt;
        }
        if (cover < 0.5) return false;
        out = 0xFF000000u | uint32_t(std::lround(acc[0] / cover)) << 16 | uint32_t(std::lround(acc[1] / cover)) << 8 | uint32_t(std::lround(acc[2] / cover));
        return true;
    }

    Shade ShadeAt(const Texture& t, double u, double v)
    {
        if (!t.shade || t.shadeW <= 0 || t.shadeH <= 0) return {};
        const double sx = std::clamp((u - 0.5) * t.shadeScale, 0.0, double(t.shadeW - 1));
        const double sy = std::clamp((v - 0.5) * t.shadeScale, 0.0, double(t.shadeH - 1));
        const int x0 = std::min(int(sx), std::max(0, t.shadeW - 2)), y0 = std::min(int(sy), std::max(0, t.shadeH - 2));
        const int x1 = std::min(x0 + 1, t.shadeW - 1), y1 = std::min(y0 + 1, t.shadeH - 1);
        const double ax = sx - x0, ay = sy - y0;
        Shade s;
        for (int c = 0; c < 3; c++)
            for (int k = 0; k < 2; k++)
            {
                auto at = [&](int x, int y) { return double((t.shade[(size_t(y) * size_t(t.shadeW) + size_t(x)) * 2 + size_t(k)] >> (8 * c)) & 255); };
                const double top = at(x0, y0) * (1 - ax) + at(x1, y0) * ax, bottom = at(x0, y1) * (1 - ax) + at(x1, y1) * ax;
                const double b = top * (1 - ay) + bottom * ay;
                if (k == 0) s.gain[c] = b / 32.0; else s.add[c] = (b - 128.0) * 2.0;
            }
        return s;
    }

    namespace
    {
        struct FlatCtx { const Texture* tex; uint32_t colour; };
        bool ShadeFlat(const void* c, double u, double v, double, uint32_t& out)
        {
            const FlatCtx& f = *static_cast<const FlatCtx*>(c);
            if (!f.tex) { out = f.colour; return true; }
            if (!Sample(*f.tex, u, v, out)) return false;
            if (f.tex->tint) out = 0xFF000000u | (((out & 0xFEFEFE) >> 1) + ((f.tex->tint & 0xFEFEFE) >> 1));
            if (f.tex->half) out = (out & 0xFFFFFF) | 0x80000000u;      // (blended where it's written)
            return true;
        }
        bool ShadeIndexed(const void* c, double u, double v, double light, uint32_t& out)
        {
            const Indexed& t = *static_cast<const Indexed*>(c);
            if (!Sample(t, u, v, light, out)) return false;
            if (t.tint) out = 0xFF000000u | (((out & 0xFEFEFE) >> 1) + ((t.tint & 0xFEFEFE) >> 1));
            return true;
        }
    }

    void Target::Triangle(const Camera& cam, const Vertex v[3], const Texture* tex, uint32_t flat, double depthBias)
    {
        const FlatCtx ctx{ tex, flat };
        Raster(cam, v, depthBias, ShadeFlat, &ctx);
    }

    void Target::Triangle(const Camera& cam, const Vertex v[3], const Indexed& tex, double depthBias)
    {
        Raster(cam, v, depthBias, ShadeIndexed, &tex);
    }

    void Target::Shadow(const Camera& cam, const Vertex v[3], const Texture& tex, double depthBias)
    {
        if (shadowed.size() != colour.size()) shadowed.assign(colour.size(), 0);
        shadowing = true;
        const FlatCtx ctx{ &tex, 0 };
        Raster(cam, v, depthBias, ShadeFlat, &ctx);
        shadowing = false;
    }

    void Target::Raster(const Camera& cam, const Vertex v[3], double depthBias, Shader shader, const void* ctx)
    {
        constexpr double Near = 4;
        double r[3], u[3], f[3];
        cam.Axes(r, u, f);
        Cam c[3];
        for (int k = 0; k < 3; k++)
        {
            const double d[3] = { v[k].x - cam.x, v[k].y - cam.y, v[k].z - cam.z };
            c[k] = { d[0] * r[0] + d[1] * r[1] + d[2] * r[2], d[0] * u[0] + d[1] * u[1] + d[2] * u[2],
                     d[0] * f[0] + d[1] * f[1] + d[2] * f[2], v[k].u, v[k].v, v[k].light };
        }
        // clipped to the near plane: up to four corners
        Cam poly[4];
        int n = 0;
        for (int k = 0; k < 3; k++)
        {
            const Cam& a = c[k];
            const Cam& b = c[(k + 1) % 3];
            const bool ina = a.z >= Near, inb = b.z >= Near;
            if (ina) poly[n++] = a;
            if (ina != inb && n < 4)
            {
                const double t = (Near - a.z) / (b.z - a.z);
                poly[n++] = { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, Near, a.u + (b.u - a.u) * t, a.v + (b.v - a.v) * t, a.l + (b.l - a.l) * t };
            }
        }
        if (n < 3) return;
        // (SetOrder) an object's: its band and its reference point's distance ahead, as the camera has them
        const bool object = hasOrder && !shadowing;
        double band = 0, refDistance = 0;
        if (object)
        {
            const double yaw = cam.yaw * Pi / 180.0;
            band = OrderBand(order, cam.x, cam.y, std::cos(yaw), std::sin(yaw));
            refDistance = (order.rx - cam.x) * f[0] + (order.ry - cam.y) * f[1] + (order.rz - cam.z) * f[2];
        }
        const double focal = Focal(cam.fov, sw);
        struct Scr { double x, y, iz, uz, vz, lz; };
        Scr s[4];
        for (int k = 0; k < n; k++)
        {
            const double iz = 1.0 / poly[k].z;
            s[k] = { sw * 0.5 + focal * poly[k].x * iz, sh * 0.5 - focal * poly[k].y * iz, iz, poly[k].u * iz, poly[k].v * iz, poly[k].l * iz };
        }
        for (int t = 1; t + 1 < n; t++)
        {
            const Scr& a = s[0];
            const Scr& b = s[t];
            const Scr& cc = s[t + 1];
            const double area = (b.x - a.x) * (cc.y - a.y) - (b.y - a.y) * (cc.x - a.x);
            if (std::abs(area) < 1e-9) continue;
            const int x0 = std::max(0, int(std::floor(std::min({ a.x, b.x, cc.x }))));
            const int x1 = std::min(sw - 1, int(std::ceil(std::max({ a.x, b.x, cc.x }))));
            const int y0 = std::max(0, int(std::floor(std::min({ a.y, b.y, cc.y }))));
            const int y1 = std::min(sh - 1, int(std::ceil(std::max({ a.y, b.y, cc.y }))));
            if (x0 > x1 || y0 > y1) continue;
            const double inv = 1.0 / area;
            for (int py = y0; py <= y1; py++)
            {
                const double qy = py + 0.5;
                for (int px = x0; px <= x1; px++)
                {
                    const double qx = px + 0.5;
                    // barycentric weights (either winding: both faces drawn)
                    const double wa = ((b.x - qx) * (cc.y - qy) - (b.y - qy) * (cc.x - qx)) * inv;
                    const double wb = ((cc.x - qx) * (a.y - qy) - (cc.y - qy) * (a.x - qx)) * inv;
                    const double wc = 1.0 - wa - wb;
                    if (wa < 0 || wb < 0 || wc < 0) continue;
                    const double iz = wa * a.iz + wb * b.iz + wc * cc.iz;
                    if (iz <= 0) continue;
                    const double z = 1.0 / iz;
                    const float d = float(1.0 / std::max(1.0, z - depthBias));
                    const size_t at = size_t(py) * size_t(sw) + size_t(px);
                    if (d <= depth[at]) continue;       // (an object's: the ground in front of it)
                    // an object's: over another object only if it's nearer by the battle's order (or, of the same
                    // band, its own depth); the ground's depth left as it was
                    const float e = object ? OrderValue(band, refDistance, z - depthBias) : 0.0f;
                    if (object && e <= ordered[at]) continue;
                    uint32_t out = 0;
                    const double tu = (wa * a.uz + wb * b.uz + wc * cc.uz) * z, tv = (wa * a.vz + wb * b.vz + wc * cc.vz) * z;
                    const double tl = (wa * a.lz + wb * b.lz + wc * cc.lz) * z;
                    if (!shader(ctx, tu, tv, tl, out)) continue;
                    if (shadowing)
                    {
                        // a shadow: what's there times its colour, once
                        if (shadowed[at]) continue;
                        shadowed[at] = 1;
                        const uint32_t was = colour[at];
                        auto ch = [&](int sh) { return uint32_t((((was >> sh) & 255) * ((out >> sh) & 255) + 127) / 255) << sh; };
                        colour[at] = 0xFF000000u | ch(16) | ch(8) | ch(0);
                        continue;
                    }
                    if ((out >> 24) < 0xFF)
                    {
                        // (round 548) half over what's there, each channel averaged; the depth left as it was
                        const uint32_t was = colour[at];
                        colour[at] = 0xFF000000u | (((was & 0xFEFEFE) >> 1) + ((out & 0xFEFEFE) >> 1));
                        continue;
                    }
                    colour[at] = out;
                    if (object) ordered[at] = e;
                    else depth[at] = d;
                }
            }
        }
    }

    void Target::Resolve(uint32_t* out) const
    {
        const int n = super * super;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                uint32_t acc[3] = { 0, 0, 0 };
                for (int j = 0; j < super; j++)
                    for (int i = 0; i < super; i++)
                    {
                        const uint32_t c = colour[size_t(y * super + j) * size_t(sw) + size_t(x * super + i)];
                        acc[0] += (c >> 16) & 255; acc[1] += (c >> 8) & 255; acc[2] += c & 255;
                    }
                out[size_t(y) * size_t(w) + size_t(x)] = 0xFF000000u | (acc[0] / uint32_t(n)) << 16 | (acc[1] / uint32_t(n)) << 8 | (acc[2] / uint32_t(n));
            }
    }
}
