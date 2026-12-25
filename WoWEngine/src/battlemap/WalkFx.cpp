// MODERN ([Modern] "3D effects"): what the 3D view's pixel shader effects show (platform/Gpu3D.h FxScene,
// platform/shaders/Fx3D.hlsl): each weapon's firing in its own look (heat rays, lightning, sprays, tracers, flak,
// heavy shells...), shells' trails, explosions' glows, sparks, shock rings and fireballs, and the coloured light they
// all throw. A look only: it reads the battle and changes nothing of it (no random numbers of the game's drawn).
#include "battlemap/BattleMap.h"
#include "platform/Gpu3D.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

namespace wow
{
    namespace
    {
        using gpu3d::Fx;

        struct Rgb { float r, g, b; };

        // how a weapon looks. The kinds of weapon are OBJ.ojd's own (the types' OTYPE_ names)
        enum class Look
        {
            None, Heat, RapidHeat, Uv, Xray, Electric, Glue, Psychic, Freeze, Neutraliser, Handlers, Infiltrate,
            PomPom, Cannon, AntiAir, Naval, Howitzer, Canister, Mortar, Explosive, BlackDust, ShockBomb, Capacitor, AirBomb
        };

        struct Weapon { Look look; Rgb rgb; float size; };

        Weapon WeaponLook(int t)
        {
            const Rgb red{ 1.0f, 0.30f, 0.08f }, orange{ 1.0f, 0.62f, 0.20f }, flame{ 1.0f, 0.48f, 0.12f },
                      violet{ 0.62f, 0.22f, 1.0f }, pale{ 0.55f, 1.0f, 0.72f }, spark{ 0.35f, 0.62f, 1.0f },
                      glue{ 0.55f, 0.62f, 0.16f }, magenta{ 1.0f, 0.25f, 0.85f }, ice{ 0.45f, 0.85f, 1.0f },
                      sickly{ 0.70f, 0.95f, 0.15f }, pink{ 0.85f, 0.45f, 1.0f }, white{ 0.70f, 0.95f, 1.0f },
                      green{ 0.45f, 1.0f, 0.35f }, dust{ 0.10f, 0.08f, 0.10f };
            switch (t)
            {
            case 427: return { Look::RapidHeat, red, 3.0f };          // 12 KrK rapid heat ray
            case 428: return { Look::RapidHeat, red, 3.8f };          // 18 KrK
            case 429: return { Look::Heat, red, 5.0f };               // 38 KrK
            case 430: return { Look::Heat, red, 6.0f };               // 46 KrK
            case 431: return { Look::Uv, violet, 6.0f };              // 62 KrK UV ray
            case 432: return { Look::Xray, pale, 7.0f };              // 80 KrK X-ray
            case 437: return { Look::Electric, spark, 4.0f };         // EMR charge pulsers
            case 438: return { Look::Electric, spark, 5.0f };
            case 439: return { Look::Electric, spark, 6.0f };
            case 440: return { Look::Handlers, orange, 2.0f };
            case 410: return { Look::Glue, glue, 6.0f };
            case 411: return { Look::Glue, glue, 7.0f };
            case 412: return { Look::Glue, glue, 8.0f };
            case 700: case 701: case 702: return { Look::Psychic, magenta, 6.0f + float(t - 700) };    // mind weapons
            case 803: case 804: case 805: return { Look::Freeze, ice, 4.0f + float(t - 803) };
            case 806: case 807: case 808: return { Look::Psychic, sickly, 6.0f + float(t - 806) };     // scare
            case 809: case 810: case 811: return { Look::Psychic, pink, 6.0f + float(t - 809) };       // control brain
            case 800: case 801: case 802: return { Look::Infiltrate, white, 2.0f };
            case 939: return { Look::Neutraliser, white, 6.0f };
            case 413: case 414: return { Look::PomPom, orange, t == 413 ? 1.6f : 2.0f };
            case 415: return { Look::Cannon, orange, 1.0f };          // 3, 6, 13, 18 pounders
            case 416: return { Look::Cannon, orange, 1.3f };
            case 417: return { Look::Cannon, orange, 1.7f };
            case 418: return { Look::Cannon, orange, 2.0f };
            case 441: case 442: case 443: return { Look::AntiAir, flame, 1.6f + 0.4f * float(t - 441) };
            case 419: return { Look::Naval, orange, 2.0f };           // 3.9 to 12 inch naval guns
            case 420: return { Look::Naval, orange, 2.4f };
            case 421: return { Look::Naval, orange, 2.8f };
            case 422: return { Look::Naval, orange, 3.3f };
            case 423: return { Look::Naval, orange, 4.0f };
            case 424: case 425: case 426: return { Look::Howitzer, orange, 1.8f + 0.4f * float(t - 424) };
            case 433: case 434: case 435: case 436: return { Look::Canister, green, 1.4f + 0.3f * float(t - 433) };
            case 457: case 458: case 459: return { Look::Mortar, orange, 0.9f + 0.2f * float(t - 457) };
            case 697: case 698: case 699: return { Look::Explosive, flame, 1.5f + 0.4f * float(t - 697) };
            case 407: case 408: case 409: return { Look::BlackDust, dust, 1.0f + 0.3f * float(t - 407) };
            case 915: case 916: case 917: return { Look::BlackDust, dust, 1.0f + 0.3f * float(t - 915) };     // (their canisters)
            case 706: case 707: case 708: return { Look::ShockBomb, spark, 1.6f + 0.4f * float(t - 706) };
            case 938: return { Look::Capacitor, ice, 2.2f };          // high energy capacitor shells
            case 1003: case 1004: case 1005: return { Look::AirBomb, flame, 2.0f + 0.5f * float(t - 1003) };
            case 949: case 950: case 951: return { Look::None, white, 1.0f };     // drone targets
            default: return { Look::Cannon, orange, 1.2f };
            }
        }

        // a number 0-1 from a few, the same each time (the look's own dice, not the game's)
        float Dice(uint32_t a, uint32_t b)
        {
            uint32_t h = a * 2654435761u ^ (b + 0x9E3779B9u) * 2246822519u;
            h ^= h >> 15; h *= 3266489917u; h ^= h >> 13;
            return float(h & 0xFFFF) / 65535.0f;
        }

        Fx Item(Fx::Kind kind, const float* a, const float* b, float ra, float rb, Rgb c, float strength, float age = 0, float seed = 0)
        {
            Fx f;
            f.kind = kind;
            for (int k = 0; k < 3; k++) { f.a[k] = a[k]; f.b[k] = b ? b[k] : a[k]; f.rgb[k] = (&c.r)[k]; }
            f.ra = ra; f.rb = rb; f.strength = strength; f.age = age; f.seed = seed;
            return f;
        }

        gpu3d::FxLight Lamp(const float* a, const float* b, float reach, Rgb c, float strength)
        {
            gpu3d::FxLight l;
            for (int k = 0; k < 3; k++) { l.a[k] = a[k]; l.b[k] = b ? b[k] : a[k]; l.rgb[k] = (&c.r)[k]; }
            l.reach = reach; l.strength = strength;
            return l;
        }

        gpu3d::FxHaze Haze(const float* a, const float* b, float radius, float strength, float age = -1, float seed = 0)
        {
            gpu3d::FxHaze h;
            for (int k = 0; k < 3; k++) { h.a[k] = a[k]; h.b[k] = b ? b[k] : a[k]; }
            h.radius = radius; h.strength = strength; h.age = age; h.seed = seed;
            return h;
        }

        void Along(const float* a, const float* b, float t, float* out) { for (int k = 0; k < 3; k++) out[k] = a[k] + (b[k] - a[k]) * t; }

        // one shot on its way from a to b, its short trail behind it
        void Shot(gpu3d::FxScene& out, const float* a, const float* b, float width, Rgb c, float seed, double time)
        {
            const float len = std::max(1.0f, std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]));
            const float at = float(std::fmod(time * 1300.0 / len + seed * 0.37, 1.0));
            float head[3], tail[3];
            Along(a, b, at, head);
            Along(a, b, std::max(0.0f, at - 70.0f / len), tail);
            out.items.push_back(Item(Fx::Tracer, head, tail, width, width * 0.4f, c, 1.0f));
        }

        // how big a gun's hit looks beside its picture: the light guns' small
        float HitSize(Look look, float size)
        {
            switch (look)
            {
            case Look::PomPom: return 0.35f;
            case Look::AntiAir: return 0.7f;
            case Look::Cannon: return std::min(1.0f, 0.55f + 0.22f * size);
            case Look::Mortar: return 1.0f;
            default: return 1.0f;
            }
        }

        // the blast at a gun's mouth: a gout of flame thrown out toward what's aimed at (`rise`: a lobbing gun's barrel up),
        // a big one's gas vented aside too and smoke rolling out ahead; a glow, but no light thrown on the ground
        void Muzzle(gpu3d::FxScene& out, const float* at, const float* toward, float size, Rgb c, float seed, bool smoke, double time, float rise = 0)
        {
            float d[3] = { toward[0] - at[0], toward[1] - at[1], 0 };
            const float flat = std::max(0.001f, std::hypot(d[0], d[1]));
            d[0] /= flat; d[1] /= flat;
            d[2] = rise > 0 ? rise : std::clamp((toward[2] - at[2]) / flat, -0.5f, 0.5f);
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float& v : d) v /= len;
            const uint32_t beat = uint32_t(time * 24.0);
            const float flick = 0.85f + 0.3f * Dice(beat, uint32_t(seed * 997.0f));
            const float reach = 17 * size * flick;
            auto point = [&](float along, float aside, float up, float* p) {
                p[0] = at[0] + d[0] * along - d[1] * aside;
                p[1] = at[1] + d[1] * along + d[0] * aside;
                p[2] = at[2] + d[2] * along + up;
            };
            float tip[3];
            point(reach, 0, 0, tip);
            const float shape = seed + Dice(beat, 5) * 7.0f;
            if (smoke)
                for (int k = 0; k < 3; k++)
                {
                    float p[3];
                    point(reach * (0.55f + 0.3f * float(k)), (Dice(uint32_t(seed * 97.0f), uint32_t(k)) - 0.5f) * 10 * size, (3 + 2 * float(k)) * size, p);
                    const float radius = (4.5f + 1.5f * float(k)) * size;
                    out.items.push_back(Item(Fx::Smoke, p, nullptr, radius, radius, { 0.46f, 0.43f, 0.39f }, 0.85f - 0.18f * float(k), 0.25f + 0.15f * float(k), seed + float(k)));
                }
            out.items.push_back(Item(Fx::Blast, at, tip, reach * 0.19f, reach * 0.19f, c, 1.0f, 0, shape));
            if (size > 0.8f)
                for (const float side : { -1.0f, 1.0f })
                {
                    float vent[3];
                    point(reach * 0.12f, side * reach * 0.4f, 0, vent);
                    out.items.push_back(Item(Fx::Blast, at, vent, reach * 0.11f, reach * 0.11f, c, 0.85f, 0, shape + side));
                }
            out.items.push_back(Item(Fx::Glow, at, nullptr, 3.5f * size, 3.5f * size, c, 0.7f * flick));
        }
    }

    // the guns firing now, as WalkBeams found them: each in its weapon's look
    void BattleMap::WalkFxBeams(gpu3d::FxScene& out) const
    {
        const double time = out.time;
        for (const Walk::FxBeam& beam : walk.fxBeams)
        {
            const Weapon w = WeaponLook(beam.weapon);
            if (w.look == Look::None) continue;
            const float* a = beam.a;
            const float* b = beam.b;
            const float r = w.size, seed = float(beam.seed % 977) * 0.13f;
            const float flick = 0.8f + 0.2f * Dice(beam.seed, uint32_t(time * 24.0));
            // the continuous weapons reach their target; the rockets' and mortars' guns only flash at the mouth
            auto beamLight = [&](float reach, float strength) { out.lights.push_back(Lamp(a, b, reach, w.rgb, strength * flick)); };
            auto tip = [&](float size, float strength) { out.items.push_back(Item(Fx::Glow, b, nullptr, size, size, w.rgb, strength * flick)); };
            auto mouth = [&](float size) { out.items.push_back(Item(Fx::Glow, a, nullptr, size, size, w.rgb, flick)); };
            // sparks thrown off where a beam strikes
            auto sparks = [&](int n, Rgb c, float speed) {
                for (int k = 0; k < n; k++)
                {
                    const float life = float(std::fmod(time * 2.6 + Dice(beam.seed, uint32_t(k)), 1.0));
                    const uint32_t roll = uint32_t(time * 2.6 + Dice(beam.seed, uint32_t(k)));
                    const float ang = Dice(uint32_t(k) + roll * 31, beam.seed) * 6.2831853f;
                    const float out_ = speed * (0.4f + Dice(roll, uint32_t(k) * 7 + beam.seed));
                    auto at = [&](float t, float* p) {
                        p[0] = b[0] + std::cos(ang) * out_ * t;
                        p[1] = b[1] + std::sin(ang) * out_ * t;
                        p[2] = b[2] + out_ * 1.6f * t - out_ * 2.2f * t * t;
                    };
                    float head[3], tail[3];
                    at(life, head);
                    at(std::max(0.0f, life - 0.16f), tail);
                    out.items.push_back(Item(Fx::Tracer, head, tail, 1.3f, 0.4f, c, 1.0f - life));
                }
            };
            switch (w.look)
            {
            case Look::Heat:
            case Look::RapidHeat:
                out.items.push_back(Item(Fx::HeatRay, a, b, r, r * 1.25f, w.rgb, 1.0f, w.look == Look::RapidHeat ? 1.0f : 0.0f, seed));
                mouth(r * 3.0f);
                tip(r * 4.5f, 1.0f);
                out.items.push_back(Item(Fx::Burst, b, nullptr, r * 6.0f, r * 6.0f, w.rgb, 0.8f, 0.25f, seed + float(int(time * 14.0) % 7)));
                sparks(6, { 1.0f, 0.7f, 0.3f }, 26);
                out.haze.push_back(Haze(a, b, r * 4.0f, 3.5f, -1, seed));
                out.haze.push_back(Haze(b, nullptr, r * 7.0f, 5.0f, -1, seed + 1));
                beamLight(r * 11.0f, 0.35f);
                break;
            case Look::Uv:
                out.items.push_back(Item(Fx::HeatRay, a, b, r, r * 1.3f, w.rgb, 1.0f, 0.0f, seed));
                out.items.push_back(Item(Fx::HeatRay, a, b, r * 2.4f, r * 2.8f, { 0.25f, 0.05f, 0.7f }, 0.35f, 0.0f, seed + 9));
                mouth(r * 3.0f);
                tip(r * 5.0f, 1.0f);
                sparks(5, { 0.8f, 0.55f, 1.0f }, 24);
                out.haze.push_back(Haze(a, b, r * 3.0f, 1.8f, -1, seed));
                beamLight(r * 12.0f, 0.45f);
                break;
            case Look::Xray:
                out.items.push_back(Item(Fx::Rings, a, b, r * 1.3f, r * 1.6f, w.rgb, 1.0f, 1.0f, seed));
                out.items.push_back(Item(Fx::Bolt, a, b, r * 0.7f, r * 0.7f, w.rgb, 0.45f, 0, seed + 4));
                mouth(r * 3.5f);
                tip(r * 6.0f, 1.0f);
                sparks(7, { 0.8f, 1.0f, 0.85f }, 30);
                out.haze.push_back(Haze(a, b, r * 3.5f, 4.0f, -1, seed));
                beamLight(r * 12.0f, 0.5f);
                break;
            case Look::Electric:
            {
                out.items.push_back(Item(Fx::Bolt, a, b, r, r, w.rgb, 1.0f, 0, seed));
                // forks leaping off the arc, and more about the thing struck
                const uint32_t strike = uint32_t(time * 12.0);
                for (int k = 0; k < 5; k++)
                {
                    float from[3], to[3];
                    Along(a, b, k < 2 ? 0.25f + 0.5f * Dice(beam.seed + uint32_t(k), strike) : 1.0f, from);
                    const float ang = Dice(strike + uint32_t(k) * 13, beam.seed) * 6.2831853f, len = 16 + 30 * Dice(strike, uint32_t(k));
                    to[0] = from[0] + std::cos(ang) * len;
                    to[1] = from[1] + std::sin(ang) * len;
                    to[2] = from[2] + (Dice(beam.seed, strike + uint32_t(k)) - 0.6f) * len;
                    out.items.push_back(Item(Fx::Bolt, from, to, r * 0.55f, r * 0.3f, w.rgb, 0.8f, 0, seed + float(k) * 3.1f + float(strike % 50)));
                }
                mouth(r * 3.5f);
                tip(r * 6.0f, 1.0f);
                sparks(5, { 0.75f, 0.9f, 1.0f }, 22);
                beamLight(r * 20.0f, 1.15f);
                break;
            }
            case Look::Glue:
                out.items.push_back(Item(Fx::Spray, a, b, r, r * 1.8f, w.rgb, 1.0f, 0, seed));
                out.items.push_back(Item(Fx::Smoke, b, nullptr, r * 2.6f, r * 2.6f, w.rgb, 0.9f, 0.25f, seed + float(int(time * 3.0) % 9)));
                break;
            case Look::Psychic:
                out.items.push_back(Item(Fx::Rings, a, b, r, r * 1.7f, w.rgb, 0.85f, 0.12f, seed));
                mouth(r * 2.2f);
                out.haze.push_back(Haze(a, b, r * 3.0f, 3.0f, -1, seed));
                out.haze.push_back(Haze(b, nullptr, r * 8.0f, 6.0f, -1, seed + 2));
                beamLight(r * 9.0f, 0.45f);
                break;
            case Look::Freeze:
                out.items.push_back(Item(Fx::HeatRay, a, b, r * 0.85f, r * 1.8f, w.rgb, 0.85f, 2.0f, seed));
                out.items.push_back(Item(Fx::Smoke, b, nullptr, r * 4.0f, r * 4.0f, { 0.75f, 0.88f, 1.0f }, 0.55f, float(std::fmod(time * 0.9, 0.8)), seed));
                mouth(r * 2.5f);
                tip(r * 5.0f, 0.9f);
                beamLight(r * 16.0f, 0.8f);
                break;
            case Look::Neutraliser:
                out.items.push_back(Item(Fx::Rings, a, b, r, r, w.rgb, 0.9f, 0.55f, seed));
                out.items.push_back(Item(Fx::Glow, b, nullptr, r * 3.0f, r * 3.0f, w.rgb, 0.9f));
                mouth(r * 2.5f);
                out.haze.push_back(Haze(b, nullptr, r * 6.0f, 4.0f, -1, seed));
                beamLight(r * 10.0f, 0.6f);
                break;
            case Look::Handlers:
                sparks(5, w.rgb, 14);
                break;
            case Look::Infiltrate:
                out.haze.push_back(Haze(b, nullptr, 26, 3.0f, -1, seed));
                break;
            // the light guns and the pounders: one shot at a time
            case Look::PomPom:
            {
                const Rgb pale{ 1.0f, 0.93f, 0.62f };
                const float len = std::max(1.0f, std::hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]));
                // (only the round itself, a thin line on its way: no flash, no light)
                const float at = float(std::fmod(time * 1900.0 / len + seed * 0.37, 1.0));
                float head[3], tail[3];
                Along(a, b, at, head);
                Along(a, b, std::max(0.0f, at - 30.0f / len), tail);
                out.items.push_back(Item(Fx::Tracer, head, tail, 0.6f, 0.6f, pale, 0.9f, 1.0f));
                break;
            }
            case Look::AntiAir:
            {
                Muzzle(out, a, b, 0.4f, { 1.0f, 0.75f, 0.35f }, seed, false, time);
                Shot(out, a, b, 2.4f, w.rgb, seed, time);
                if (w.look == Look::AntiAir)
                {
                    // a puff of flak by the target
                    const double cycle = time * 1.4 + seed;
                    const uint32_t n = uint32_t(cycle);
                    const float age = float(cycle - double(n));
                    const float p[3] = { b[0] + (Dice(n, beam.seed) - 0.5f) * 40, b[1] + (Dice(n + 1, beam.seed) - 0.5f) * 40, b[2] + (Dice(n + 2, beam.seed) - 0.5f) * 30 };
                    out.items.push_back(Item(Fx::Smoke, p, nullptr, 7, 7, { 0.16f, 0.15f, 0.14f }, 0.8f, age, float(n % 31)));
                    if (age < 0.35f) out.items.push_back(Item(Fx::Burst, p, nullptr, 8, 8, w.rgb, 0.8f, age * 2.8f, float(n % 17)));
                }
                break;
            }
            case Look::Cannon:
                Muzzle(out, a, b, 0.5f + 0.3f * r, { 1.0f, 0.62f, 0.20f }, seed, r > 1.2f, time);
                Shot(out, a, b, 2.2f + 0.7f * r, w.rgb, seed, time);
                break;
            // the lobbing guns: the flash at the mouth, the shells drawn as they fly (WalkFxShells)
            case Look::Naval:
            case Look::Howitzer:
                Muzzle(out, a, b, r * 0.9f, { 1.0f, 0.60f, 0.18f }, seed, true, time, w.look == Look::Howitzer ? 0.6f : 0.25f);
                out.haze.push_back(Haze(a, nullptr, 22 * r, 6.0f, -1, seed));
                break;
            case Look::Canister:
                Muzzle(out, a, b, r, w.rgb, seed, true, time, 0.6f);
                break;
            case Look::ShockBomb:
            case Look::Capacitor:
                Muzzle(out, a, b, r, w.rgb, seed, false, time, 0.6f);
                for (int k = 0; k < 3; k++)
                {
                    const uint32_t strike = uint32_t(time * 14.0);
                    const float ang = Dice(strike + uint32_t(k), beam.seed) * 6.2831853f;
                    const float to[3] = { a[0] + std::cos(ang) * 16 * r, a[1] + std::sin(ang) * 16 * r, a[2] + (Dice(beam.seed, strike + uint32_t(k)) - 0.5f) * 20 * r };
                    out.items.push_back(Item(Fx::Bolt, a, to, 2.0f, 1.0f, w.rgb, 0.9f, 0, seed + float(k)));
                }
                break;
            case Look::Mortar:
            case Look::Explosive:
                Muzzle(out, a, b, r * 0.9f, { 1.0f, 0.60f, 0.20f }, seed, true, time, 0.9f);
                break;
            case Look::BlackDust:
                out.items.push_back(Item(Fx::Smoke, a, nullptr, 18 * r, 18 * r, { 0.07f, 0.05f, 0.08f }, 1.0f, 0.2f, seed));
                break;
            case Look::AirBomb:
            case Look::None:
                break;
            }
        }
    }

    // the shells and canisters in the air, each with its trail; `back` updates before where they are now (the frames
    // between two updates)
    void BattleMap::WalkFxShells(gpu3d::FxScene& out, double back) const
    {
        const double time = out.time;
        for (const ViewObject& o : objects)     // (those in view, as their pictures are)
        {
            if (o.effect < 0 || size_t(o.effect) >= effects.size()) continue;
            const Effect& e = effects[size_t(o.effect)];
            if (!e.alive || e.kind != EffectKind::Shell) continue;
            const bool gas = IsGas(e.type);
            const Weapon w = WeaponLook(gas ? e.type : e.gun ? e.gun : 415);
            const double age = std::max(0, ticks - e.born);
            const double shift = std::clamp(back, 0.0, age);
            auto at = [&](double k, float* p) {
                const double x = double(e.x) - double(e.vx) * k, y = double(e.y) - double(e.vy) * k;
                p[0] = float(x); p[1] = float(y);
                // (back along its arc: its height isn't the ground's under it, its climb slowing by g an update)
                p[2] = float(double(land.HeightAt(int(e.x), int(e.y))) + double(e.lift) - double(e.vz) * k + double(e.g) * k * (k + 1.0) * 0.5);
            };
            float head[3], tail[3];
            at(shift, head);
            const float seed = float(e.serial % 613) * 0.21f, r = w.size;
            // a trail of puffs behind it
            auto puffs = [&](int n, double gap, float radius, Rgb c, float strength) {
                // (laid at fixed times, so each stays where it was and fades; not carried along behind)
                const double now = double(ticks) - shift;
                const double since = std::fmod(now, gap);
                for (int k = 0; k < n; k++)
                {
                    const double ago = shift + since + gap * k;
                    if (ago > age) break;
                    float p[3];
                    at(ago, p);
                    const float laid = float(std::fmod((now - since) / gap - k, 97.0));
                    out.items.push_back(Item(Fx::Smoke, p, nullptr, radius, radius, c, strength, float((since + gap * k) / (gap * n)), seed + laid));
                }
            };
            auto trail = [&](double updates, float width, Rgb c, float strength) {
                at(shift + std::min(updates, age - shift), tail);
                out.items.push_back(Item(Fx::Tracer, head, tail, width, width * 0.4f, c, strength));
            };
            if (gas || w.look == Look::BlackDust)
            {
                puffs(5, 1.0, 13 * r, { 0.08f, 0.06f, 0.09f }, 1.0f);
                out.items.push_back(Item(Fx::Smoke, head, nullptr, 16 * r, 16 * r, { 0.12f, 0.07f, 0.13f }, 1.0f, 0.15f, seed + float(std::fmod(time, 9.0))));
                continue;
            }
            switch (w.look)
            {
            case Look::Naval:
            case Look::Howitzer:
                trail(0.7, 1.4f * r, { 1.0f, 0.55f, 0.15f }, 0.9f);
                puffs(8, 1.0, 2.6f * r, { 0.38f, 0.36f, 0.34f }, 0.55f);
                out.items.push_back(Item(Fx::Glow, head, nullptr, 5 * r, 5 * r, w.rgb, 0.9f));
                out.haze.push_back(Haze(head, nullptr, 5 * r, 1.5f, -1, seed));
                out.lights.push_back(Lamp(head, nullptr, 40 * r, w.rgb, 0.7f));
                break;
            case Look::Canister:
                trail(1.0, 2.2f * r, w.rgb, 0.9f);
                puffs(3, 1.6, 5.0f * r, { 0.20f, 0.34f, 0.16f }, 0.5f);
                out.items.push_back(Item(Fx::Glow, head, nullptr, 6 * r, 6 * r, w.rgb, 0.85f));
                out.lights.push_back(Lamp(head, nullptr, 45 * r, w.rgb, 0.75f));
                break;
            case Look::ShockBomb:
            case Look::Capacitor:
            {
                trail(1.0, 2.4f * r, w.rgb, 1.0f);
                out.items.push_back(Item(Fx::Glow, head, nullptr, 8 * r, 8 * r, w.rgb, 1.0f));
                const uint32_t strike = uint32_t(time * 16.0);
                for (int k = 0; k < 3; k++)
                {
                    const float ang = Dice(strike + uint32_t(k) * 5, e.serial) * 6.2831853f;
                    const float to[3] = { head[0] + std::cos(ang) * 14 * r, head[1] + std::sin(ang) * 14 * r, head[2] + (Dice(e.serial, strike + uint32_t(k)) - 0.5f) * 24 * r };
                    out.items.push_back(Item(Fx::Bolt, head, to, 1.8f, 0.8f, w.rgb, 0.85f, 0, seed + float(k)));
                }
                out.lights.push_back(Lamp(head, nullptr, 55 * r, w.rgb, 0.9f));
                break;
            }
            case Look::PomPom:
                at(shift + std::min(0.5, age - shift), tail);
                out.items.push_back(Item(Fx::Tracer, head, tail, 0.6f, 0.6f, { 1.0f, 0.93f, 0.62f }, 0.9f, 1.0f));
                break;
            case Look::AirBomb:
                trail(0.8, 1.4f, { 0.55f, 0.55f, 0.6f }, 0.55f);
                puffs(3, 1.3, 4.0f, { 0.45f, 0.44f, 0.42f }, 0.4f);
                break;
            default:
                trail(0.8, 1.4f * r, w.rgb, 0.9f);
                puffs(3, 1.4, 3.0f * r, { 0.45f, 0.43f, 0.40f }, 0.4f);
                out.lights.push_back(Lamp(head, nullptr, 30 * r, w.rgb, 0.45f));
                break;
            }
        }
    }

    // what of a flying object's frame is fire (bright, warm or white): its colour, and how big; false when it's smoke,
    // water or earth. Kept by sprite, frame and colours.
    bool BattleMap::WalkFxHot(const ViewObject& o, Walk::FxHot& out) const
    {
        if (!o.sprite || o.effect < 0 || size_t(o.effect) >= effects.size()) return false;
        const Effect& e = effects[size_t(o.effect)];
        // not fire, however bright their pictures: the flags (0x17B, the move order's 0x17C), the wakes and splashes
        // (0x3C7, 0x3C8), the water's glints (0x3CA-0x3CC) and a unit going under (0x3DC, 0x3DE)
        const bool notFire = e.type == 0x17B || e.type == 0x17C || e.type == 0x3C7 || e.type == 0x3C8 || (e.type >= 0x3CA && e.type <= 0x3CC) ||
                             e.type == 0x3DC || e.type == 0x3DE;
        if (!e.alive || e.kind == EffectKind::Shell || notFire) return false;
        const int frame = e.counter >> 8;
        const ShadeTable* shade = ShadeFor(o);
        if (!shade || shade->Levels() <= 0) return false;
        int level = o.level >= 0 ? o.level : 0;
        if (o.level < 0)
            if (auto et = setup.units->find(e.type); et != setup.units->end()) level = (et->second.fieldA1 & 0xFFFF) >> 2;
        level = std::clamp(level, 0, shade->Levels() - 1);
        const uint32_t* colours = shade->Level(level);
        const auto key = std::make_tuple(o.sprite, frame, colours);
        auto it = walk.fxHot.find(key);
        if (it == walk.fxHot.end())
        {
            Walk::FxHot hot;
            if (const IndexedImage* image = res.GetFrame(o.sprite, frame); image && image->width > 0 && image->height > 0)
            {
                double sum[3] = { 0, 0, 0 };
                int count = 0;
                double every[3] = { 0, 0, 0 };
                int drawn = 0;
                for (const uint8_t c : image->pixels)
                {
                    if (c == 0) continue;
                    const uint32_t v = colours[c];
                    const int red = int((v >> 16) & 255), green = int((v >> 8) & 255), blue = int(v & 255);
                    every[0] += red; every[1] += green; every[2] += blue;
                    drawn++;
                    if (!((red > 185 && green > 80 && red >= blue + 50) || (red > 225 && green > 225 && blue > 190))) continue;
                    sum[0] += red; sum[1] += green; sum[2] += blue;
                    count++;
                }
                if (drawn > 0)
                {
                    for (int k = 0; k < 3; k++) hot.dull[k] = float(every[k] / drawn / 255.0);
                    hot.soft = float(std::sqrt(double(drawn) / 3.14159265));
                }
                if (count >= 10 && e.kind != EffectKind::Smoke)
                {
                    const double top = std::max({ sum[0], sum[1], sum[2], 1.0 });
                    for (int k = 0; k < 3; k++) hot.rgb[k] = float(sum[k] / top);
                    hot.radius = float(std::sqrt(double(count) / 3.14159265));     // (a disc of that many pixels)
                }
            }
            it = walk.fxHot.emplace(key, hot).first;
        }
        out = it->second;
        if (e.kind == EffectKind::Smoke) out.radius = 0;
        return out.radius > 0;
    }

    // a weapon hit's or a smoke's picture with no fire in it, which the shader draws as a puff (`hot` WalkFxHot's)
    bool BattleMap::WalkFxSoft(const ViewObject& o, const Walk::FxHot& hot) const
    {
        if (hot.soft <= 0 || o.effect < 0 || size_t(o.effect) >= effects.size()) return false;
        const Effect& e = effects[size_t(o.effect)];
        return e.alive && e.kind != EffectKind::Shell && (e.gun != 0 || e.kind == EffectKind::Smoke);
    }

    // the explosions and fires: their glows, sparks, shock rings and light, each its weapon's way
    void BattleMap::WalkFxBlasts(gpu3d::FxScene& out, bool replace) const
    {
        const double time = out.time;
        struct Blast { float p[3]; float radius, age; Rgb rgb; const Effect* e; };
        std::vector<Blast> blasts;
        for (const ViewObject& o : objects)
        {
            Walk::FxHot hot;
            if (!WalkFxHot(o, hot))
            {
                // (in their place) the smoke and the earth thrown up, smooth
                if (replace && WalkFxSoft(o, hot))
                {
                    const Effect& s = effects[size_t(o.effect)];
                    const float p[3] = { s.x, s.y, float(land.HeightAt(int(s.x), int(s.y))) + s.lift + hot.soft * 0.5f };
                    const float age = s.frames > 1 ? std::clamp(float(s.counter) / float((s.frames - 1) << 8), 0.0f, 1.0f) : 0.3f;
                    const float puff = hot.soft * (s.gun && WeaponLook(s.gun).look == Look::PomPom ? 0.45f : 1.15f);
                    out.items.push_back(Item(Fx::Smoke, p, nullptr, puff, puff, { hot.dull[0], hot.dull[1], hot.dull[2] }, 0.85f,
                                             age * 0.7f, float(s.serial % 613) * 0.29f));
                }
                continue;
            }
            const Effect& e = effects[size_t(o.effect)];
            Blast b;
            b.p[0] = e.x; b.p[1] = e.y;
            b.p[2] = float(land.HeightAt(int(e.x), int(e.y))) + e.lift + hot.radius * 0.5f;
            const Weapon look = WeaponLook(e.gun);
            b.radius = std::max(hot.radius, hot.soft * 0.9f) * (e.gun ? HitSize(look.look, look.size) : 1.0f);
            b.age = e.frames > 1 ? std::clamp(float(e.counter) / float((e.frames - 1) << 8), 0.0f, 1.0f) : 0.3f;
            b.rgb = { hot.rgb[0], hot.rgb[1], hot.rgb[2] };
            b.e = &e;
            blasts.push_back(b);
        }
        // the biggest first; one close inside a bigger shares that one's light and ring
        std::stable_sort(blasts.begin(), blasts.end(), [](const Blast& x, const Blast& y) { return x.radius > y.radius; });
        std::vector<const Blast*> led;
        for (const Blast& b : blasts)
        {
            const float seed = float(b.e->serial % 613) * 0.17f;
            const float fade = 1.0f - b.age * b.age;
            const Weapon w = WeaponLook(b.e->gun);
            const bool electric = b.e->gun && (w.look == Look::ShockBomb || w.look == Look::Capacitor || w.look == Look::Electric);
            const bool canister = b.e->gun && w.look == Look::Canister;
            // (deeper than the picture's average: laid over one another, pale colours burn to white)
            const Rgb c = electric ? w.rgb : canister ? Rgb{ 0.6f, 1.0f, 0.25f } : Rgb{ b.rgb.r, b.rgb.g * b.rgb.g * 0.9f, b.rgb.b * b.rgb.b * b.rgb.b };
            const bool pom = b.e->gun && w.look == Look::PomPom;
            const Rgb tint = pom ? Rgb{ 1.0f, 0.88f, 0.58f } : c;
            if (replace) out.items.push_back(Item(Fx::Fireball, b.p, nullptr, b.radius * 1.7f, b.radius * 1.7f, tint, pom ? 0.7f : 1.0f, b.age, seed));
            bool inside = false;
            for (const Blast* big : led)
                if (std::hypot(big->p[0] - b.p[0], big->p[1] - b.p[1]) < (big->radius + b.radius) * 1.5f) { inside = true; break; }
            // (one glow and one light for a cluster: many stacked wash the picture out)
            if (inside) continue;
            led.push_back(&b);
            // how much of a blast it is: a small flame's picture (the units' little fires) gives only a little light
            const float big = std::clamp((b.radius - 6.0f) / 12.0f, 0.0f, 1.0f);
            // (a pom-pom's hit is only a little pale puff of light: no rays, no sparks)
            if (pom)
            {
                out.items.push_back(Item(Fx::Glow, b.p, nullptr, b.radius * 1.5f, b.radius * 1.5f, tint, 0.5f * fade));
                out.lights.push_back(Lamp(b.p, nullptr, b.radius * 4.0f, tint, 0.7f * fade));
                continue;
            }
            const bool heavy = b.e->gun && (w.look == Look::Naval || w.look == Look::Howitzer || w.look == Look::AirBomb || w.look == Look::Explosive);
            const bool light = b.e->gun && (w.look == Look::PomPom || w.look == Look::AntiAir || w.look == Look::Cannon);
            out.items.push_back(Item(Fx::Glow, b.p, nullptr, b.radius * 1.8f, b.radius * 1.8f, c, (light ? 0.6f : 0.8f) * fade * (0.3f + 0.7f * big)));
            if (b.age < 0.45f && big > 0.3f)
            {
                const float rays = b.radius * (heavy ? 2.2f : light ? 1.3f : 1.7f);
                out.items.push_back(Item(Fx::Burst, b.p, nullptr, rays, rays, c, light ? 0.7f : 1.0f, b.age / 0.45f, seed));
            }
            out.lights.push_back(Lamp(b.p, nullptr, std::min(360.0f, b.radius * 3.0f + big * (30 + b.radius * (light ? 3.0f : 5.0f))), c, (light ? 1.6f : 2.2f) * fade * (0.12f + 0.88f * big)));
            if (!light && big > 0.3f) out.haze.push_back(Haze(b.p, nullptr, b.radius * 1.4f, 1.8f * fade, -1, seed));
            if (electric)
                for (int k = 0; k < 6; k++)
                {
                    const uint32_t strike = uint32_t(time * 12.0);
                    const float ang = Dice(strike + uint32_t(k) * 11, b.e->serial) * 6.2831853f, len = b.radius * (1.0f + 1.4f * Dice(strike, uint32_t(k)));
                    const float to[3] = { b.p[0] + std::cos(ang) * len, b.p[1] + std::sin(ang) * len, b.p[2] + (Dice(b.e->serial, strike + uint32_t(k)) - 0.6f) * len };
                    out.items.push_back(Item(Fx::Bolt, b.p, to, 3.0f, 1.0f, w.rgb, fade, 0, seed + float(k)));
                }
            // sparks flung out and falling
            if (b.radius > 6)
            {
                const int n = light ? 3 : std::min(9, int(b.radius * 0.4f) + (heavy ? 3 : 0));
                for (int k = 0; k < n; k++)
                {
                    const float ang = Dice(b.e->serial, uint32_t(k)) * 6.2831853f;
                    const float speed = b.radius * (0.8f + 1.6f * Dice(uint32_t(k), b.e->serial));
                    const float lift = b.radius * (0.8f + 2.0f * Dice(b.e->serial + uint32_t(k), 7));
                    auto at = [&](float t, float* p) {
                        p[0] = b.p[0] + std::cos(ang) * speed * t;
                        p[1] = b.p[1] + std::sin(ang) * speed * t;
                        p[2] = b.p[2] + lift * t - lift * 1.4f * t * t;
                    };
                    float head[3], tail[3];
                    at(b.age, head);
                    at(std::max(0.0f, b.age - 0.12f), tail);
                    out.items.push_back(Item(Fx::Tracer, head, tail, 1.5f, 0.5f, electric ? w.rgb : Rgb{ 1.0f, 0.68f, 0.25f }, fade));
                }
            }
        }
    }

    // the whole lot for this frame, handed to the GPU painter (its next Draw)
    void BattleMap::WalkFxBuild(gpu3d::Painter& gpu, double back, double focusX, double focusY) const
    {
        gpu3d::FxScene out;
        out.time = double(SDL_GetTicks()) / 1000.0;
        WalkFxShells(out, back);
        WalkFxBeams(out);
        WalkFxBlasts(out, setup.effects3D == 2);
        // only so many of each are drawn (Gpu3D.cpp): the nearest the middle of the view first
        auto near = [&](const float* a, const float* b) {
            const double x = (double(a[0]) + b[0]) * 0.5 - focusX, y = (double(a[1]) + b[1]) * 0.5 - focusY;
            return x * x + y * y;
        };
        std::stable_sort(out.lights.begin(), out.lights.end(), [&](const gpu3d::FxLight& x, const gpu3d::FxLight& y) { return near(x.a, x.b) < near(y.a, y.b); });
        std::stable_sort(out.haze.begin(), out.haze.end(), [&](const gpu3d::FxHaze& x, const gpu3d::FxHaze& y) { return near(x.a, x.b) < near(y.a, y.b); });
        std::stable_sort(out.items.begin(), out.items.end(), [&](const Fx& x, const Fx& y) { return near(x.a, x.b) < near(y.a, y.b); });
        if (std::getenv("WOWENGINE_WALK_TIME") && !out.Empty())
            SDL_Log("Walk about: effects, %zu shapes, %zu lights, %zu hot patches of air", out.items.size(), out.lights.size(), out.haze.size());
        // the smoke first, under the light
        const size_t keep = std::min<size_t>(out.items.size(), 1024);
        out.items.resize(keep);
        std::stable_partition(out.items.begin(), out.items.end(), [](const Fx& f) { return f.kind == Fx::Smoke; });
        gpu.SetFx(std::move(out));
    }
}
