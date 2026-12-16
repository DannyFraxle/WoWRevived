// A battle map's scenery (dat\<sector>.nsb): the trees, buildings, fences and walls the designers placed, loaded by
// EnterBattleMap (0x439770) when [Debug] "Load scenery" (default 1) is on, into the world's +0x11C list. The file
// is the object list's save (WObjectList 0x47D240 / 0x47D360): u32 0, the tag BMOL, a u32 count, then each object
// as its u32 type and its class's own Load (vtbl+8) without tags. For the classes the files use:
//   scenery (WScenery 0x4895E0): x, y (clamped to the map)
//   trees, types 0xCF-0xD4 (0x48F3B0): x, y, then a value at +0xC8
//   bridges, types 445-447 (0x48D0A0): six dwords, x, y and the two ends
//   (round 606, the engine's own: the original has no 59 in its files and crashes on one) the Railway Platform,
//   type 59 (core/Station.h): x, y, its heading in degrees
// See docs/BATTLEMAP.md.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <span>
#include <vector>
#include "core/DetMath.h"
#include "core/Random.h"
#include <algorithm>
#include <cmath>

namespace wow
{
    struct SceneryObject
    {
        int type = 0;
        int x = 0, y = 0;
        int extra[4] = {};      // a tree's +0xC8; a bridge's two ends (x1, y1, x2, y2); a station's heading
    };

    // Throws FormatError when the data isn't a BMOL list or runs short.
    std::vector<SceneryObject> LoadScenery(std::span<const uint8_t> data);
    // (round 376) the list written back as the file is laid out (LoadScenery reads it again the same)
    std::vector<uint8_t> WriteScenery(const std::vector<SceneryObject>& objects);

    // An object put on the battle map: its type and world position (+0x78, +0x7C, +0x84 above the ground)
    struct PlacedObject
    {
        int type = 0;
        float x = 0, y = 0, z = 0;
        int extra[4] = {};      // a bridge's two ends (x1, y1, x2, y2); a station's (type 59) heading
        int roll = -1;          // the rand() % 100 its light part took as it started (0x48DE80), or -1
        int circle = -1;        // a circle's tree: which circle (counted in the list's order), its parent
        // +0xB8 bit 2: set by the base constructor (0x489E20 -> 0x47D828) for the type the object is made as,
        // 0xCF-0xE5, before WScenery's constructor (0x489380) rolls it burnt and changes the type: a tree made
        // burnt is still a tree (no footprint, in nothing's way)
        bool tree = false;
        // MODERN (the map edit panel, docs/BATTLEMAP.md "The map edit panel"): turned this many degrees from the way
        // the game drew it (0: as drawn; a station keeps its own heading in extra[0]), and the scenery type Walk about
        // and the 3D view draw in its place (0: its own)
        int heading = 0;
        int look = 0;
        // (the map edit panel) tipped this many degrees forward (pitch, about its x axis) and sideways (bank, the roll,
        // about its y axis) before it's turned; its z above is how far it's raised from the ground (below, sunk)
        int pitch = 0, bank = 0;
    };

    // What the battle map makes of the list (0x47D240 then ActivateAll 0x47D030), with the game's rand():
    //  - every scenery object (WScenery 0x489380), as it's made: with more than 3 enemy units and buildings in the
    //    sector (dword_4F7430), a rand() and, under (0x8000 / 7) x (count - 3), a tree of types 0xD5-0xE5 becomes
    //    its burnt red-weed kind (0x399-0x3A9)
    //  - a tree circle (0xCF-0xD4, 0x48F410), as it starts: srand(its saved value), then 8, 4 or 2 trees (0xCF / 0xD2
    //    first) of the C (0xD5 + rand() % 7) or D (0xDC + rand() % 10) kinds round its centre, the first at angle
    //    rand() & 0xFFF of 4096, each a further 4096 / n on, at rand() % its radius (the unit table's +0x44)
    //  - an object with a light part (the street lamp's 334, 0x48DE80), as it starts: rand() % 100, which says
    //    whether the light stays (rolls(type) says which types do)
    // radius(type) gives that word. The objects start in the list's order after everything's loaded; the circles'
    // trees are put after the rest. *Provisional*: the order of the rand() calls of objects other than trees and
    // lights isn't traced.
    template <typename Radius, typename Rolls>
    std::vector<PlacedObject> PlaceScenery(const std::vector<SceneryObject>& objects, int enemyCount, Radius radius, Rolls rolls);
    template <typename Radius>
    std::vector<PlacedObject> PlaceScenery(const std::vector<SceneryObject>& objects, int enemyCount, Radius radius)
    {
        return PlaceScenery(objects, enemyCount, radius, [](int) { return false; });
    }

    namespace scenery
    {
        // 0x489380: the burnt kind of a tree, or the type as it was. The ambient-sound scenery (0x4890A0: 0x2AE-0x2B5,
        // 940, 994-996) draws its rand() the same way, and under the same mark all but 0x2AE-0x2B0, 0x2B5, 995 and 996
        // become 0x3AC (940). (None of those types is in OBJ.ojd, so they've no sound, +0xA2, and draw nothing; the
        // rand() is what matters.)
        inline int Burnt(int type, int enemyCount)
        {
            if (enemyCount <= 3) return type;
            int r = random::Rand();
            if (r >= (0x8000 / (10 - 3)) * (enemyCount - 3)) return type;
            if (type >= 0xD5 && type <= 0xE5) return type - 0xD5 + 0x399;
            if ((type >= 0x2B1 && type <= 0x2B4) || type == 940 || type == 994) return 940;
            return type;
        }

        // Whether the factory (0x446B30) builds the type on WScenery, whose constructor makes the roll above: not the
        // bridges (445-447: 0x48D050 -> 0x489E20, the plain base) nor the other types it builds elsewhere
        inline bool RollsBurnt(int type)
        {
            if (type >= 445 && type <= 447) return false;
            if (type == 0x116 || (type >= 0x118 && type <= 0x121)) return false;
            if ((type >= 824 && type <= 844) || (type >= 905 && type <= 914)) return false;
            return true;
        }
    }

    template <typename Radius, typename Rolls>
    std::vector<PlacedObject> PlaceScenery(const std::vector<SceneryObject>& objects, int enemyCount, Radius radius, Rolls rolls)
    {
        std::vector<PlacedObject> out;
        std::vector<std::pair<const SceneryObject*, size_t>> starts; // in the list's order: a circle, or an object's index
        for (const SceneryObject& o : objects)
        {
            int type = scenery::RollsBurnt(o.type) ? scenery::Burnt(o.type, enemyCount) : o.type;
            if (o.type >= 0xCF && o.type <= 0xD4)
            {
                random::Rand(); // the circle's own seed (0x48F343), replaced by the saved one
                starts.push_back({ &o, 0 });
                continue;
            }
            PlacedObject p{ type, float(o.x), float(o.y), 0.0f };
            p.tree = o.type >= 0xCF && o.type <= 0xE5;
            if ((o.type >= 445 && o.type <= 447) || o.type == 59) std::copy(o.extra, o.extra + 4, p.extra);
            if (rolls(type)) starts.push_back({ nullptr, out.size() });
            out.push_back(p);
        }
        int circle = -1;
        for (const auto& [c, index] : starts)
        {
            if (!c)
            {
                out[index].roll = random::Rand() % 100;
                continue;
            }
            circle++;
            random::Seed(uint32_t(c->extra[0]));
            static const int Counts[6] = { 8, 4, 2, 8, 4, 2 };
            const int n = Counts[c->type - 0xCF];
            const int first = c->type < 0xD2 ? 0xD5 : 0xDC;
            const int kinds = c->type < 0xD2 ? 7 : 10;
            int angle = random::Rand() & 0xFFF;
            const int step = 0x1000 / n;
            const int r = radius(c->type);
            for (int i = 0; i < n; i++)
            {
                int dist = r ? random::Rand() % r : random::Rand();
                // 0x43FE90: x4096-of-a-turn angle to radians, cos and sin times the distance, as floats
                double a = double(angle) * 0.000244140625 * 6.283185307;
                float dx = float(detmath::Cos(a) * float(dist)), dy = float(detmath::Sin(a) * float(dist));   // (update 282: the engine's own)
                angle += step;
                int type = random::Rand() % kinds + first;
                type = scenery::Burnt(type, enemyCount);
                PlacedObject tree{ type, float(c->x) + dx, float(c->y) + dy, 0.0f };
                tree.circle = circle;
                tree.tree = true;
                out.push_back(tree);
            }
        }
        return out;
    }

    // (the map edit panel) "name=<number>" in a line, 0 when it isn't there
    inline int NamedNumber(const std::string& line, const char* name)
    {
        const size_t at = line.find(name);
        if (at == std::string::npos) return 0;
        return std::atoi(line.c_str() + at + std::strlen(name));
    }

    // (round 487, V034-PLAN.md 1.9) the scenery the battle map editor placed in a sector, kept beside the save as
    // <save>.sceneryNN: a line "<type> <x> <y>" each, world units; ; starts a note
    inline std::string PlacedSceneryText(const std::vector<PlacedObject>& placed)
    {
        std::string text = "; WoW Engine: scenery placed in the battle map editor (type x y)\r\n";
        for (const PlacedObject& o : placed)
        {
            text += std::to_string(o.type) + " " + std::to_string(int(o.x)) + " " + std::to_string(int(o.y));
            // (round 561) a bridge's two ends after it
            if (o.type >= 445 && o.type <= 447) for (int e : o.extra) text += " " + std::to_string(e);
            if (o.type == 59) text += " " + std::to_string(o.extra[0]);         // (round 606) a station's heading
            // (the map edit panel) named, after the numbers, so an engine before it reads the line as it did
            if (o.heading) text += " turn=" + std::to_string(o.heading);
            if (o.look) text += " look=" + std::to_string(o.look);
            if (int(o.z)) text += " z=" + std::to_string(int(o.z));
            if (o.pitch) text += " pitch=" + std::to_string(o.pitch);
            if (o.bank) text += " bank=" + std::to_string(o.bank);
            text += "\r\n";
        }
        return text;
    }
    inline std::vector<PlacedObject> ParsePlacedScenery(std::string_view text)
    {
        std::vector<PlacedObject> placed;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find('\n', at);
            if (end == std::string_view::npos) end = text.size();
            std::string line(text.substr(at, end - at));
            at = end + 1;
            if (const size_t note = line.find(';'); note != std::string::npos) line.resize(note);
            int type = 0, x = 0, y = 0, e[4] = {};
            const int got = std::sscanf(line.c_str(), "%d %d %d %d %d %d %d", &type, &x, &y, &e[0], &e[1], &e[2], &e[3]);
            if (got < 3 || type <= 0) continue;
            PlacedObject o;
            o.type = type;
            if (got == 7) for (int k = 0; k < 4; k++) o.extra[k] = e[k];
            if (type == 59 && got >= 4) o.extra[0] = e[0];
            o.x = float(x);
            o.y = float(y);
            o.roll = 0;
            o.heading = NamedNumber(line, "turn=");
            o.look = NamedNumber(line, "look=");
            o.z = float(NamedNumber(line, "z="));
            o.pitch = NamedNumber(line, "pitch=");
            o.bank = NamedNumber(line, "bank=");
            placed.push_back(o);
        }
        return placed;
    }
    // MODERN (the map edit panel, docs/BATTLEMAP.md "The map edit panel"): a change to one of the map's own scenery
    // objects (the .nsb's, and a tree circle's trees), kept beside the save as <save>.mapeditNN. The object is known
    // by its type and the place the loading put it (Prop::keyX / keyY, as "Scenery stays destroyed" knows it); it's
    // taken away, or stands at (x, y) as `type`, turned `heading` degrees, drawn as `look` in 3D (0: its own)
    struct MapEditRecord
    {
        int was = 0, keyX = 0, keyY = 0;
        bool removed = false;
        int type = 0, x = 0, y = 0, heading = 0, look = 0;
        int z = 0, pitch = 0, bank = 0;     // (after the others, when any is set: an older line reads as 0)
    };
    inline std::string MapEditText(const std::vector<MapEditRecord>& records)
    {
        std::string text = "; WoW Engine: the map's own scenery changed in the map edit panel\r\n"
                           "; (type x y as loaded) remove | (type x y as loaded) set type x y heading look [z pitch bank]\r\n";
        for (const MapEditRecord& r : records)
        {
            text += std::to_string(r.was) + " " + std::to_string(r.keyX) + " " + std::to_string(r.keyY);
            if (r.removed) text += " remove";
            else text += " set " + std::to_string(r.type) + " " + std::to_string(r.x) + " " + std::to_string(r.y) + " " +
                         std::to_string(r.heading) + " " + std::to_string(r.look);
            if (!r.removed && (r.z || r.pitch || r.bank))
                text += " " + std::to_string(r.z) + " " + std::to_string(r.pitch) + " " + std::to_string(r.bank);
            text += "\r\n";
        }
        return text;
    }
    inline std::vector<MapEditRecord> ParseMapEdits(std::string_view text)
    {
        std::vector<MapEditRecord> out;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find('\n', at);
            if (end == std::string_view::npos) end = text.size();
            std::string line(text.substr(at, end - at));
            at = end + 1;
            if (const size_t note = line.find(';'); note != std::string::npos) line.resize(note);
            MapEditRecord r;
            char word[16] = {};
            if (std::sscanf(line.c_str(), "%d %d %d %15s", &r.was, &r.keyX, &r.keyY, word) < 4 || r.was <= 0) continue;
            if (std::string_view(word) == "remove") r.removed = true;
            else if (std::string_view(word) != "set" ||
                     std::sscanf(line.c_str(), "%*d %*d %*d %*s %d %d %d %d %d %d %d %d", &r.type, &r.x, &r.y, &r.heading, &r.look, &r.z, &r.pitch, &r.bank) < 3 || r.type <= 0)
                continue;
            out.push_back(r);
        }
        return out;
    }
}
