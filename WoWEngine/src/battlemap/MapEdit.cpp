// MODERN (docs/BATTLEMAP.md "The map edit panel"): the battle map editor's panel at the side of the battle (Y). It
// gathers the editor's hands-on tools in one place and adds what the keys didn't have:
//  - Select: an object clicked (a piece of scenery, a vehicle, a building) is named with its place; dragged, it moves;
//    the buttons nudge it, turn it (scenery made again at any heading from its own model, core/IobMaker TurnIob;
//    vehicles by their heading), replace it with another scenery type, give it another type's look in the 3D views
//    (Walk about, the 3D Battleview), or take it away.
//  - Add: the scenery types (the game's maps' own, or every type) a page at a time; one picked follows the mouse as
//    the editor's placement tool does and is set down with a click.
//  - Height: the ground under a sized brush raised, lowered, flattened, smoothed, made water or land, while the left
//    button is held.
//  - Paint: the ground's picture laid from a sample taken anywhere on the map (the clone brush's strokes, so they're
//    kept and undone as its are), or the kind of ground painted: impassable, no building, plain land.
// Everything is kept with the save as the editor's other edits are: the ground (<save>.groundNN), the scenery the
// editor placed (<save>.sceneryNN, with its heading and look) and the map's own scenery changed (<save>.mapeditNN,
// core/Scenery.h MapEditRecord). Ctrl+Z undoes a move, a drag or a stroke, as the editor's own.
// In the 3D view (Walk about, the 3D Battleview) it works the same: objects picked as that view draws them
// (Walk.cpp WalkPickObject), the tools on the ground's point under its mouse, and only what an edit changed made again
// there once the button's let go (MapEditWalkUpdate).
#include "battlemap/BattleMap.h"
#include "core/EngineText.h"
#include "core/IobMaker.h"
#include "frontend/Canvas.h"
#include "frontend/Resources.h"
#include "warmap/WarMap.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace wow
{
    namespace
    {
        // the panel's buttons' actions (MapEditButton::action)
        enum Action
        {
            AClose = 1, ATab = 2, ATurn = 3, ANudge = 4, ADelete = 5, ALetGo = 6, AList = 7, AType = 8, APage = 9,
            AAllTypes = 10, AHeightTool = 11, ARadius = 12, AStrength = 13, APaintTool = 14, APickSample = 15,
            ASample = 16, AOwnLook = 17, APose = 18,       // APose: axis x 10 + the step (0-3: -15, -1, +1, +15)
        };
        constexpr int PanelWidth = 212;
        constexpr int PanelFont = 0x72;
        constexpr int NudgeStep = 10;          // world units a press of a nudge button
        constexpr int TurnStep = 15;           // degrees a press of a turn button (or a turn of the wheel)
        constexpr int MaxRadius = 24, MaxStrength = 12, MaxSamples = 6;
        constexpr int TexturePixels = 8;       // the texture brush's radius in the ground picture, per step of the size

        uint32_t Darker(uint32_t c) { return ((c >> 1) & 0x7F7F7Fu) - ((c >> 3) & 0x1F1F1Fu); }

        std::string Fill(Resources& res, int id, const std::string& value)
        {
            return enginetext::FillText(res.String(id), value);
        }
    }

    // ---- the panel's place and buttons ----

    Rect BattleMap::MapEditRect() const
    {
        // at the right of the panels' space, clear of the minimap when that stands there too (above it or below it)
        const int w = std::min(PanelWidth, hudW / 2);
        int top = 6, foot = hudH - 6;
        if (miniShown && miniPicture && !hudHidden && miniX + miniW > hudW - w - 6)
        {
            if (miniY + miniH / 2 < hudH / 2) top = miniY + miniH + 6;
            else foot = miniY - 6;
        }
        if (foot - top < 160) { top = 6; foot = hudH - 6; }
        return { hudW - w - 6, top, w, foot - top };
    }

    std::vector<BattleMap::MapEditButton> BattleMap::MapEditLayout() const
    {
        std::vector<MapEditButton> out;
        const Rect p = MapEditRect();
        const Font* font = res.GetFont(PanelFont);
        const int lh = (font ? font->Height() : 12) + 6;
        const int x = p.x + 4, w = p.w - 8, bottom = p.y + p.h - 4;
        int y = p.y + 4;
        auto label = [&](const std::string& text) {
            // a line of text, wrapped to the panel's width, a row each
            std::string wrapped = font ? WrapText(*font, text, w - 4) : text;
            size_t at = 0;
            while (at <= wrapped.size())
            {
                size_t end = wrapped.find('\n', at);
                if (end == std::string::npos) end = wrapped.size();
                if (y + lh <= bottom) out.push_back({ { x, y, w, lh - 2 }, 0, 0, wrapped.substr(at, end - at), false, true });
                y += lh - 2;
                at = end + 1;
            }
        };
        struct Item { int action, param; std::string text; bool lit; };
        auto row = [&](std::initializer_list<Item> items) {
            if (y + lh > bottom) return;
            const int n = int(items.size()), gap = 3, bw = (w - gap * (n - 1)) / std::max(1, n);
            int bx = x;
            for (const Item& it : items)
            {
                out.push_back({ { bx, y, bw, lh }, it.action, it.param, it.text, it.lit, false });
                bx += bw + gap;
            }
            y += lh + 3;
        };
        auto text = [&](int id) { return res.String(id); };
        const MapEditPanel& m = mapEdit;

        // the title, and the cross that puts the panel away
        out.push_back({ { x, y, w - lh - 4, lh }, 0, 0, text(enginetext::MxTitle), false, true });
        out.push_back({ { x + w - lh, y, lh, lh }, AClose, 0, "X", false, false });
        y += lh + 4;
        row({ { ATab, MeSelect, text(enginetext::MxSelect), m.tab == MeSelect }, { ATab, MeAdd, text(enginetext::MxAdd), m.tab == MeAdd },
              { ATab, MeHeight, text(enginetext::MxHeight), m.tab == MeHeight }, { ATab, MePaint, text(enginetext::MxPaint), m.tab == MePaint } });
        y += 4;

        // a page of the type list (Add, Replace, Look in 3D)
        auto typeList = [&]() {
            const std::vector<int> types = MapEditTypes();
            row({ { AAllTypes, 0, text(enginetext::MxMapTypes), !m.allTypes }, { AAllTypes, 1, text(enginetext::MxAllTypes), m.allTypes } });
            const int rowsLeft = std::max(1, (bottom - y - 2 * (lh + 3) - lh) / (lh + 3));
            const int per = rowsLeft;
            const int pages = std::max(1, int((types.size() + size_t(per) - 1) / size_t(per)));
            const int page = std::clamp(m.page, 0, pages - 1);
            for (int i = page * per; i < int(types.size()) && i < (page + 1) * per; i++)
            {
                const int t = types[size_t(i)];
                bool lit = false;
                if (m.list == 1) lit = tool && tool->scenery && tool->type == t;
                else if (m.list == 2 && m.selProp >= 0 && size_t(m.selProp) < props.size()) lit = props[size_t(m.selProp)].type == t;
                else if (m.list == 3 && m.selProp >= 0 && size_t(m.selProp) < props.size()) lit = props[size_t(m.selProp)].look == t;
                row({ { AType, t, MapEditTypeName(t), lit } });
            }
            row({ { APage, -1, text(enginetext::MxPrevious), false },
                  { 0, 0, Fill(res, enginetext::MxPage, std::to_string(page + 1) + " / " + std::to_string(pages)), false },
                  { APage, 1, text(enginetext::MxNext), false } });
            for (MapEditButton& b : out) if (b.action == 0 && !b.label) b.label = true;
            if (m.list != 1) row({ { AList, 0, text(enginetext::MxCloseList), false } });
        };

        switch (m.tab)
        {
        case MeSelect:
        {
            const Prop* prop = m.selProp >= 0 && size_t(m.selProp) < props.size() && props[size_t(m.selProp)].alive ? &props[size_t(m.selProp)] : nullptr;
            const Unit* unit = nullptr;
            for (const Unit& u : units) if (u.id == m.selUnit && m.selUnit >= 0) { unit = &u; break; }
            if (!prop && !unit) { label(text(enginetext::MxClickObject)); label(text(enginetext::MxDrag)); break; }
            if (prop) label(text(enginetext::MxScenery) + ": " + MapEditTypeName(prop->type));
            else label(text(unit->vehicle ? enginetext::MxVehicle : enginetext::MxBuilding) + ": " + MapEditTypeName(unit->type));
            // a row for each axis: its name and value, then -15, -1, +1, +15 (the angles shown -180 to 180; "-" where
            // the selection can't go that way)
            auto signedAngle = [](int a) { a = ((a % 360) + 360) % 360; return std::to_string(a > 180 ? a - 360 : a); };
            auto pose = [&](int axis, const std::string& name, const std::string& value) {
                if (y + lh > bottom) return;
                const int lw = std::min(84, w / 3), gap = 3, bw = (w - lw - gap * 4) / 4;
                out.push_back({ { x, y, lw, lh }, 0, 0, name + " " + value, false, true });
                static const char* Steps[4] = { "-15", "-1", "+1", "+15" };
                int bx = x + lw + gap;
                for (int k = 0; k < 4; k++, bx += bw + gap) out.push_back({ { bx, y, bw, lh }, APose, axis * 10 + k, Steps[k], false, false });
                y += lh + 3;
            };
            const bool vehicle = unit && unit->vehicle;
            pose(0, "X", std::to_string(int(prop ? prop->x : unit->x)));
            pose(1, "Y", std::to_string(int(prop ? prop->y : unit->y)));
            pose(2, "Z", prop ? std::to_string(int(std::lround(prop->z))) : std::string("-"));
            pose(3, text(enginetext::MxYaw), prop ? signedAngle(prop->heading) : vehicle ? signedAngle((unit->heading & 0xFFF) * 360 / 4096) : std::string("-"));
            pose(4, text(enginetext::MxPitch), prop ? signedAngle(prop->pitch) : std::string("-"));
            pose(5, text(enginetext::MxRoll), prop ? signedAngle(prop->bank) : std::string("-"));
            y += 2;
            if (prop)
            {
                row({ { AList, 2, text(enginetext::MxReplace), m.list == 2 }, { AList, 3, text(enginetext::MxLook3D), m.list == 3 } });
            }
            row({ { ADelete, 0, text(enginetext::MxDelete), false }, { ALetGo, 0, text(enginetext::MxLetGo), false } });
            if (prop && prop->look)
            {
                label(Fill(res, enginetext::MxLookNote, MapEditTypeName(prop->look)));
                row({ { AOwnLook, 0, text(enginetext::MxOwnLook), false } });
            }
            if (prop && (m.list == 2 || m.list == 3)) { y += 4; typeList(); }
            break;
        }
        case MeAdd:
            label(text(enginetext::MxPickType));
            label(text(enginetext::MxUnitsKey));
            typeList();
            break;
        case MeHeight:
        {
            static const int Tools[6] = { enginetext::MxRaise, enginetext::MxLower, enginetext::MxFlatten, enginetext::MxSmooth, enginetext::MxWater, enginetext::MxLand };
            for (int k = 0; k < 6; k += 2)
                row({ { AHeightTool, k, text(Tools[k]), m.heightTool == k }, { AHeightTool, k + 1, text(Tools[k + 1]), m.heightTool == k + 1 } });
            row({ { ARadius, -1, "-", false }, { 0, 0, Fill(res, enginetext::MxSize, std::to_string(m.radius)), false }, { ARadius, 1, "+", false } });
            row({ { AStrength, -1, "-", false }, { 0, 0, Fill(res, enginetext::MxStrength, std::to_string(m.strength)), false }, { AStrength, 1, "+", false } });
            for (MapEditButton& b : out) if (b.action == 0) b.label = true;
            label(text(enginetext::MxHoldLand));
            break;
        }
        case MePaint:
        {
            row({ { APaintTool, 0, text(enginetext::MxTexture), m.paintTool == 0 }, { APaintTool, 1, text(enginetext::MxImpassable), m.paintTool == 1 } });
            row({ { APaintTool, 2, text(enginetext::MxNoBuild), m.paintTool == 2 }, { APaintTool, 3, text(enginetext::MxPlainLand), m.paintTool == 3 } });
            row({ { ARadius, -1, "-", false }, { 0, 0, Fill(res, enginetext::MxSize, std::to_string(m.radius)), false }, { ARadius, 1, "+", false } });
            for (MapEditButton& b : out) if (b.action == 0) b.label = true;
            if (m.paintTool == 0)
            {
                row({ { APickSample, 0, text(enginetext::MxPickSample), m.picking } });
                for (size_t k = 0; k < m.samples.size(); k++)
                    row({ { ASample, int(k), Fill(res, enginetext::MxSample, std::to_string(k + 1)) + "  (" + std::to_string(m.samples[k].first) + ", " +
                            std::to_string(m.samples[k].second) + ")", int(k) == m.sample } });
                if (m.picking) label(text(enginetext::MxClickSample));
                else if (m.samples.empty()) label(text(enginetext::MxPickFirst));
            }
            label(text(enginetext::MxHoldLand));
            break;
        }
        default: break;
        }
        // the note, at the foot
        if (m.noteTicks > 0 && !m.note.empty())
        {
            y = std::max(y, bottom - lh);
            out.push_back({ { x, bottom - lh, w, lh }, 0, 0, m.note, false, true });
        }
        return out;
    }

    void BattleMap::DrawMapEdit(Canvas& canvas) const
    {
        const Rect p = MapEditRect();
        uint32_t* px = canvas.Pixels();
        const int cw = canvas.Width(), ch = canvas.Height();
        auto put = [&](int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < cw && y < ch) px[size_t(y) * size_t(cw) + size_t(x)] = c; };
        auto box = [&](const Rect& r, uint32_t fill, uint32_t edge, bool darken) {
            for (int y = r.y; y < r.y + r.h; y++)
                for (int x = r.x; x < r.x + r.w; x++)
                {
                    if (x < 0 || y < 0 || x >= cw || y >= ch) continue;
                    const bool onEdge = x == r.x || y == r.y || x == r.x + r.w - 1 || y == r.y + r.h - 1;
                    uint32_t& c = px[size_t(y) * size_t(cw) + size_t(x)];
                    c = onEdge ? edge : darken ? Darker(c) : fill;
                }
        };
        const bool human = res.Human();
        const uint32_t edge = human ? 0xB89A58u : 0xC04030u;
        box(p, 0, edge, true);
        for (const MapEditButton& b : MapEditLayout())
        {
            if (b.label)
            {
                canvas.DrawString(PanelFont, b.text, { b.r.x + 2, b.r.y + 3, b.r.w - 4, b.r.h }, 0);
                continue;
            }
            const bool hover = walk.on ? b.r.Contains(walk.rawHx, walk.rawHy) : b.r.Contains(hudMouseX, hudMouseY);
            const uint32_t fill = b.lit ? (human ? 0x50607Cu : 0x7C3828u) : hover ? (human ? 0x3A4658u : 0x5A2A20u) : (human ? 0x262E3Au : 0x3A1A14u);
            box(b.r, fill, b.lit ? 0xF0E0A0u : edge, false);
            canvas.DrawString(PanelFont, b.text, { b.r.x + 2, b.r.y + 3, b.r.w - 4, b.r.h - 3 }, TextCentreX);
        }
        (void)put;
    }

    // the selection's ring (and the place a drag would set it down), and the brush's circle, on the land
    void BattleMap::DrawMapEditLand(Canvas& canvas) const
    {
        if (!mapEdit.on || !setup.editor || capturing) return;     // (not into the 3D view's pictures of the land)
        uint32_t* px = canvas.Pixels();
        const int cw = canvas.Width(), ch = canvas.Height();
        auto put = [&](int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < cw && y < ch) px[size_t(y) * size_t(cw) + size_t(x)] = c; };
        // a ring on the ground round a world point, radius r world units (squashed as the land is seen)
        auto ring = [&](float wx, float wy, int r, uint32_t c) {
            for (int k = 0; k < 96; k++)
            {
                const double a = k * 6.283185307 / 96;
                const int x = int(wx + r * std::cos(a)), y = int(wy + r * std::sin(a));
                const int hx = std::clamp(x, 0, std::max(0, land.WorldWidth() - 1)), hy = std::max(0, y);
                const int sx = x - scrollX, sy = land.ProjectY(hy, land.HeightAt(hx, hy)) - scrollY;
                put(sx, sy, c);
                put(sx + 1, sy, c);
            }
        };
        if (mapEdit.tab == MeSelect)
        {
            if (mapEdit.selProp >= 0 && size_t(mapEdit.selProp) < props.size() && props[size_t(mapEdit.selProp)].alive)
            {
                const Prop& p = props[size_t(mapEdit.selProp)];
                ring(p.x, p.y, std::max(20, Radius46(p.type)), 0xFFE060u);
            }
            for (const Unit& u : units)
                if (u.id == mapEdit.selUnit && mapEdit.selUnit >= 0)
                {
                    ring(u.x, u.y, std::max(20, Radius46(u.type)), 0xFFE060u);
                    // a vehicle or a building is set down where the button's let go: its place shown meanwhile
                    if (mapEdit.down && mapEdit.moved && mouseX >= 0)
                    {
                        const int wx = mouseX + scrollX, wy = land.ScreenYToWorldY(wx, mouseY + scrollY);
                        ring(float(wx) + mapEdit.grabX, float(wy) + mapEdit.grabY, std::max(20, Radius46(u.type)), 0x60FF60u);
                    }
                    break;
                }
            return;
        }
        if ((mapEdit.tab == MeHeight || mapEdit.tab == MePaint) && mouseX >= 0 && mouseY >= 0 && !tool)
        {
            const int wx = mouseX + scrollX, wy = land.ScreenYToWorldY(wx, mouseY + scrollY);
            // the brush: its cells (20 world units each), or the texture's picture pixels (one a world unit across)
            const int cell = std::max(1, land.Cell() >> 16);
            const int r = mapEdit.tab == MePaint && mapEdit.paintTool == 0 ? mapEdit.radius * TexturePixels : mapEdit.radius * cell;
            ring(float(wx), float(wy), r, mapEdit.picking ? 0x60C0FFu : 0xFFFFFFu);
            if (mapEdit.tab == MePaint && mapEdit.paintTool == 0 && mapEdit.sample >= 0 && size_t(mapEdit.sample) < mapEdit.samples.size() && !mapEdit.picking)
            {
                // where the sample's taken from: the picture's point back to the view's (as GroundPointAtMouse, the
                // other way; on unedited ground)
                auto [sx, sy] = mapEdit.samples[size_t(mapEdit.sample)];
                const int vx = sx - scrollX, vy = sy - land.HeightOffset() + land.TopY() + editGroundTop - scrollY;
                for (int d = -4; d <= 4; d++) { put(vx + d, vy, 0x60C0FFu); put(vx, vy + d, 0x60C0FFu); }
            }
        }
    }

    // ---- the mouse ----

    bool BattleMap::MapEditMouse(int px, int py, bool down, bool onLand)
    {
        const int hx = HudX(px), hy = HudY(py);
        // (a release ends a press on the land wherever it comes, over the panel too)
        if (!onLand && MapEditRect().Contains(hx, hy) && (down || !mapEdit.down))
        {
            if (down)
                for (const MapEditButton& b : MapEditLayout())
                    if (!b.label && b.action && b.r.Contains(hx, hy)) { sounds.push_back(0x196); MapEditAction(b.action, b.param); break; }
            return true;
        }
        if (!down)
        {
            if (!mapEdit.down) return false;
            mapEdit.down = false;
            if (mapEdit.tab == MeSelect)
            {
                if (!mapEdit.moved) return true;
                const auto [wx, wy] = MapEditWorld(mouseX, mouseY);
                const float tx = float(wx) + mapEdit.grabX, ty = float(wy) + mapEdit.grabY;
                if (mapEdit.selProp >= 0 && size_t(mapEdit.selProp) < props.size())
                {
                    moveUndo.push_back({ { DragMove{ mapEdit.selProp, mapEdit.wasX, mapEdit.wasY, -1, false, true } }, groundUndo.size() });
                    MapEditKeep(size_t(mapEdit.selProp));
                }
                else if (Unit* u = MapEditUnit())
                {
                    const size_t i = size_t(u - units.data());
                    if (u->vehicle)
                    {
                        moveUndo.push_back({ { DragMove{ u->id, u->x, u->y } }, groundUndo.size() });
                        u->x = std::clamp(tx, 0.0f, float(land.WorldWidth() - 1));
                        u->y = std::max(0.0f, ty);
                        Muster(i, int(u->x), int(u->y));
                    }
                    else
                    {
                        moveUndo.push_back({ { DragMove{ u->id, u->x, u->y, -1, true } }, groundUndo.size() });
                        EditorMoveBuilding(i, tx, ty);
                    }
                }
                if (moveUndo.size() > 200) moveUndo.erase(moveUndo.begin());
                return true;
            }
            MapEditStrokeEnd();
            return true;
        }
        if (tool) return false;                                       // the placement tool takes the land
        if (!onLand && (InMinimap(hx, hy) || GroupIconAt(hx, hy) >= 0)) return false;
        const int vx = ViewX(px), vy = ViewY(py);
        switch (mapEdit.tab)
        {
        case MeSelect:
        {
            if (!onLand) MapEditSelectAt(vx, vy);        // (in the 3D view, picked there: MapEditWalkMouse)
            if (mapEdit.selProp < 0 && mapEdit.selUnit < 0) return false;   // (nothing there: the battle's own click)
            const auto [wx, wy] = MapEditWorld(vx, vy);
            float ox = 0, oy = 0;
            if (mapEdit.selProp >= 0) { ox = props[size_t(mapEdit.selProp)].x; oy = props[size_t(mapEdit.selProp)].y; }
            else if (const Unit* u = MapEditUnit()) { ox = u->x; oy = u->y; }
            mapEdit.grabX = ox - float(wx);
            mapEdit.grabY = oy - float(wy);
            mapEdit.wasX = ox;
            mapEdit.wasY = oy;
            mapEdit.down = true;
            mapEdit.moved = false;
            mapEdit.downX = wx;                    // (the ground's point: the 3D view's mouse is a point on it)
            mapEdit.downY = wy;
            return true;
        }
        case MeHeight:
        case MePaint:
        {
            Terrain& t = editTerrain;
            if (t.width <= 1 || t.heights.empty()) return true;
            if (!editGround)
            {
                editGround = landmaker::GroundImage(editTerrain);
                editGroundTop = landmaker::GroundTop(editTerrain);
            }
            const auto [wx, wy] = MapEditWorld(vx, vy);
            const std::pair<int, int> at = MapEditPicturePoint(vx, vy);
            if (mapEdit.tab == MePaint && mapEdit.paintTool == 0)
            {
                if (mapEdit.picking || mapEdit.samples.empty())
                {
                    // the next press takes a sample of the ground's picture
                    if (mapEdit.samples.size() >= size_t(MaxSamples)) mapEdit.samples.erase(mapEdit.samples.begin());
                    mapEdit.samples.push_back(at);
                    mapEdit.sample = int(mapEdit.samples.size()) - 1;
                    mapEdit.picking = false;
                    SDL_Log("Map edit: a sample of the ground taken at %d,%d", at.first, at.second);
                    return true;
                }
                if (!groundPlain) groundPlain = editGround;
            }
            // one undo for the whole stroke, as the editor's keys keep one for each press
            groundUndo.push_back({ t.heights, t.tiles, clones.size(), paths });
            if (!groundFirst) groundFirst = groundUndo.back();
            if (groundUndo.size() > 64) groundUndo.erase(groundUndo.begin());
            mapEdit.down = true;
            mapEdit.strokeChanged = false;
            mapEdit.strokeFrom.reset();
            mapEdit.lastDabX = -100000;
            mapEdit.rebuildIn = 6;
            const int col = int((int64_t(wx) << 16) / land.Cell()), row = int((int64_t(wy) << 16) / land.Cell());
            mapEdit.flattenTo = col >= 0 && row >= 0 && col < t.width && row < t.height ? t.heights[size_t(row) * size_t(t.width) + size_t(col)] : -1;
            MapEditDab(vx, vy);
            return true;
        }
        default:
            return false;
        }
    }

    void BattleMap::MapEditMove()
    {
        if (!mapEdit.down || mouseX < 0 || mouseY < 0) return;
        if (mapEdit.tab != MeSelect) return;      // (the brush's dabs: MapEditTick)
        {
            const auto [wx, wy] = MapEditWorld(mouseX, mouseY);
            if (!mapEdit.moved && std::abs(wx - mapEdit.downX) + std::abs(wy - mapEdit.downY) < 5) return;
        }
        mapEdit.moved = true;
        // scenery follows the mouse as it goes (a vehicle or a building is set down where the button's let go)
        if (mapEdit.selProp >= 0 && size_t(mapEdit.selProp) < props.size() && props[size_t(mapEdit.selProp)].alive)
        {
            const auto [wx, wy] = MapEditWorld(mouseX, mouseY);
            const bool was = mapEdit.loading;
            mapEdit.loading = true;            // (kept with the sector once, as it's let go)
            PropGround(size_t(mapEdit.selProp), false);
            EditorMoveProp(size_t(mapEdit.selProp), float(wx) + mapEdit.grabX, float(wy) + mapEdit.grabY);
            mapEdit.loading = was;
        }
    }

    // ---- the panel in the 3D view (Walk about, the 3D Battleview) ----
    // The panel is hit there as it is in the battle's view (the HUD's space is the same). On the land, the 3D view's
    // mouse is made the battle's view's point for the ground under it (WalkMouse, the view scrolled there), so the
    // tools work on it as they do on the battle's own view; an object's picked as the 3D view shows it (WalkPickObject).

    bool BattleMap::MapEditWalkMouse(int px, int py, bool down)
    {
        const int hx = HudX(px), hy = HudY(py);
        if (MapEditRect().Contains(hx, hy) && (down || !mapEdit.down)) return MapEditMouse(px, py, down);
        if (tool || walk.ride >= 0) return false;                     // (the placement tool: the 3D view's own way)
        if (down && (InMinimap(hx, hy) || GroupIconAt(hx, hy) >= 0)) return false;
        if (!down && !mapEdit.down) return false;
        if (down && mapEdit.tab == MeSelect)
        {
            int prop = -1, unitId = -1;
            WalkPickObject(px, py, prop, unitId);
            mapEdit.list = 0;
            mapEdit.selProp = prop;
            mapEdit.selUnit = prop >= 0 ? -1 : unitId;
            if (prop < 0 && unitId < 0) return false;                  // (nothing there: the battle's own click)
            if (prop >= 0) SDL_Log("Map edit: scenery %s selected (in 3D)", MapEditTypeName(props[size_t(prop)].type).c_str());
            else if (const Unit* u = MapEditUnit()) SDL_Log("Map edit: %s selected (in 3D)", MapEditTypeName(u->type).c_str());
        }
        else if (down && mapEdit.tab != MeHeight && mapEdit.tab != MePaint) return false;
        if (!MapEditWalkGround(px, py))
        {
            if (down) return mapEdit.tab == MeSelect;                 // (the sky: the selection made, nothing held)
            MapEditWalkMouseAgain();                                  // (let go over the sky: where the mouse last was)
        }
        // (MapEditMouse takes the picture's pixels, as the mouse comes: the view's point made them, as WalkMouse does)
        const int gx = int(int64_t(mouseX) * picW / std::max(1, viewW)), gy = int(int64_t(mouseY) * picH / std::max(1, viewH));
        return MapEditMouse(gx, gy, down, true);
    }

    bool BattleMap::MapEditWalkMove(int px, int py)
    {
        if (MapEditRect().Contains(HudX(px), HudY(py)) && !mapEdit.down) return true;      // (the panel's own hover)
        const bool brush = (mapEdit.tab == MeHeight || mapEdit.tab == MePaint) && !tool;
        if (!mapEdit.down && !brush) return false;
        if (!MapEditWalkGround(px, py)) { if (!mapEdit.down) { mapEdit.walkPoint = false; mouseX = mouseY = -1; } return true; }
        MapEditMove();
        return true;
    }

    bool BattleMap::MapEditWalkGround(int px, int py)
    {
        double wx = 0, wy = 0;
        if (!WalkPick(px, py, wx, wy, nullptr, true)) return false;
        mapEdit.walkPoint = true;
        mapEdit.walkX = int(wx);
        mapEdit.walkY = int(wy);
        MapEditWalkMouseAgain();
        return true;
    }

    void BattleMap::MapEditWalkMouseAgain()
    {
        if (!walk.on || !mapEdit.walkPoint) return;
        const int wx = mapEdit.walkX, wy = mapEdit.walkY;
        const int sy = land.ProjectY(wy, land.HeightAt(wx, wy));
        ScrollTo(wx - viewW / 2, sy - viewH / 2);
        mouseX = wx - scrollX;
        mouseY = sy - scrollY;
    }

    uint64_t BattleMap::MapEditSignature(bool ground) const
    {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](const void* data, size_t n) {
            const auto* b = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
        };
        if (ground)
        {
            mix(editTerrain.heights.data(), editTerrain.heights.size() * sizeof(editTerrain.heights[0]));
            mix(editTerrain.tiles.data(), editTerrain.tiles.size() * sizeof(editTerrain.tiles[0]));
            const size_t n[2] = { clones.size(), groundUndo.size() };
            mix(n, sizeof(n));
        }
        else
            for (const Prop& p : props)
            {
                const int v[6] = { int(p.alive), int(p.x), int(p.y), p.type, p.heading, p.look };
                mix(v, sizeof(v));
            }
        return h | 1;       // (never 0: 0 is "not made yet")
    }

    std::vector<uint64_t> BattleMap::MapEditPropSignatures() const
    {
        std::vector<uint64_t> out(props.size());
        for (size_t i = 0; i < props.size(); i++)
        {
            const Prop& p = props[i];
            uint64_t h = 1469598103934665603ull;
            const int v[6] = { int(p.alive), int(std::lround(p.x * 16)), int(std::lround(p.y * 16)), p.type, p.heading, p.look };
            for (int k : v) { h ^= uint64_t(uint32_t(k)); h *= 1099511628211ull; }
            out[i] = h;
        }
        return out;
    }

    void BattleMap::MapEditWalkTick()
    {
        // the 3D view made again once an edit's done (not while the button's held: the object's ring, the brush's
        // circle show where meanwhile)
        if (!walk.on || !walk.running || walk.glideLeft > 0)
        {
            mapEdit.walkGround = 0;
            mapEdit.walkPoint = false;
            mapEdit.walkProps.clear();
            mapEdit.dirty = false;
            return;
        }
        if (!mapEdit.down) MapEditWalkUpdate();
    }

    void BattleMap::MapEditWalkUpdate()
    {
        const uint64_t g = MapEditSignature(true);
        std::vector<uint64_t> sigs = MapEditPropSignatures();
        if (!mapEdit.walkGround)
        {
            // (the 3D view was just made from the map as it stands)
            mapEdit.walkGround = g;
            mapEdit.walkProps = std::move(sigs);
            mapEdit.dirty = false;
            return;
        }
        std::vector<uint8_t> redo(props.size(), 0);
        bool any = false;
        if (g != mapEdit.walkGround)
        {
            if (!mapEdit.dirty)
            {
                // (changed with no brush's rectangle: an undo; the whole 3D view made again)
                const uint64_t started = SDL_GetTicksNS();
                WalkCapture();
                SDL_Log("Map edit: the 3D view made again in %.0f ms", double(SDL_GetTicksNS() - started) / 1e6);
                mapEdit.walkGround = g;
                mapEdit.walkProps = std::move(sigs);
                return;
            }
            WalkGroundRegion(mapEdit.dirtyX0, mapEdit.dirtyY0, mapEdit.dirtyX1, mapEdit.dirtyY1);
            // the scenery standing on the ground that moved, stood again on it
            for (size_t i = 0; i < props.size(); i++)
                if (props[i].alive && props[i].x >= mapEdit.dirtyX0 && props[i].x <= mapEdit.dirtyX1 &&
                    props[i].y >= mapEdit.dirtyY0 && props[i].y <= mapEdit.dirtyY1) { redo[i] = 1; any = true; }
        }
        mapEdit.dirty = false;
        for (size_t i = 0; i < sigs.size(); i++)
            if (i >= mapEdit.walkProps.size() || sigs[i] != mapEdit.walkProps[i]) { redo[i] = 1; any = true; }
        if (any) WalkPropsAgain(redo);
        mapEdit.walkGround = g;
        mapEdit.walkProps = std::move(sigs);
    }

    void BattleMap::MapEditTick()
    {
        if (mapEdit.noteTicks > 0) mapEdit.noteTicks--;
        MapEditWalkTick();
        if (!mapEdit.down || mapEdit.tab == MeSelect) return;
        // the brush works on while the button's held, every other update
        MapEditWalkMouseAgain();       // (in the 3D view: the same point of the world as the ground's raised under it)
        if ((viewTicks & 1) == 0 && mouseX >= 0 && mouseY >= 0) MapEditDab(mouseX, mouseY);
        // the ground made again now and then as the stroke goes (it's made in full when it ends)
        if (mapEdit.strokeChanged && --mapEdit.rebuildIn <= 0)
        {
            RebuildGround();
            mapEdit.rebuildIn = 6;
        }
    }

    bool BattleMap::MapEditWheel(int steps)
    {
        if (!mapEdit.on || !setup.editor || setup.network || steps == 0) return false;
        const int dir = steps > 0 ? 1 : -1;
        if (walk.on ? MapEditRect().Contains(walk.rawHx, walk.rawHy) : MapEditRect().Contains(hudMouseX, hudMouseY))
        {
            if (mapEdit.tab == MeAdd || mapEdit.list) mapEdit.page = std::max(0, mapEdit.page - dir);
            return true;
        }
        if (walk.on) return false;      // (in the 3D view the wheel on the land is the camera's)
        if (mapEdit.tab == MeHeight || mapEdit.tab == MePaint) { MapEditAction(ARadius, dir); return true; }
        if (mapEdit.tab == MeSelect && (mapEdit.selProp >= 0 || mapEdit.selUnit >= 0)) { MapEditAction(ATurn, dir * TurnStep); return true; }
        return false;
    }

    // ---- what the panel does ----

    void BattleMap::MapEditToggle()
    {
        mapEdit.on = !mapEdit.on;
        if (mapEdit.on)
        {
            // the battle held while the map is edited, as Space holds it (Space runs it on)
            editorPaused = true;
            SDL_Log("Map edit: the panel shown (the battle paused)");
        }
        else
        {
            if (mapEdit.down && mapEdit.tab != MeSelect) MapEditStrokeEnd();
            mapEdit.down = false;
            mapEdit.list = 0;
            mapEdit.picking = false;
            // (the last edit shown in the 3D view before the panel goes: MapEditTick stops with it)
            if (walk.on && walk.running && mapEdit.walkGround) MapEditWalkUpdate();
            mapEdit.walkGround = 0;
            mapEdit.walkProps.clear();
            SDL_Log("Map edit: the panel put away");
        }
    }

    void BattleMap::MapEditNote(std::string text)
    {
        SDL_Log("Map edit: %s", text.c_str());
        mapEdit.note = std::move(text);
        mapEdit.noteTicks = 120;
    }

    BattleMap::Unit* BattleMap::MapEditUnit()
    {
        if (mapEdit.selUnit < 0) return nullptr;
        for (Unit& u : units) if (u.id == mapEdit.selUnit && u.health > 0) return &u;
        return nullptr;
    }

    void BattleMap::MapEditAction(int action, int param)
    {
        MapEditPanel& m = mapEdit;
        switch (action)
        {
        case AClose: MapEditToggle(); return;
        case ATab:
            if (m.down && m.tab != MeSelect) MapEditStrokeEnd();
            m.down = false;
            m.tab = std::clamp(param, 0, MeTabs - 1);
            m.list = m.tab == MeAdd ? 1 : 0;
            m.page = 0;
            m.picking = false;
            if (tool && tool->scenery && m.tab != MeAdd) tool.reset();
            return;
        case ALetGo: m.selProp = m.selUnit = -1; m.list = 0; return;
        case AList:
            m.list = m.list == param ? 0 : param;
            m.page = 0;
            return;
        case AAllTypes: m.allTypes = param != 0; m.page = 0; return;
        case APage: m.page = std::max(0, m.page + param); return;
        case AHeightTool: m.heightTool = std::clamp(param, 0, 5); return;
        case APaintTool: m.paintTool = std::clamp(param, 0, 3); m.picking = false; return;
        case ARadius: m.radius = std::clamp(m.radius + param, 1, MaxRadius); return;
        case AStrength: m.strength = std::clamp(m.strength + param, 1, MaxStrength); return;
        case APickSample: m.picking = !m.picking; return;
        case ASample: if (param >= 0 && size_t(param) < m.samples.size()) m.sample = param; m.picking = false; return;
        default: break;
        }
        // the type list: a type picked to place, to replace the selection with, or to draw it as in 3D
        if (action == AType)
        {
            if (m.list == 1 || m.tab == MeAdd)
            {
                // the editor's placement tool, with the type's own model as the hologram (set down by EditorPlaceScenery)
                StartPlacing(param, true);
                MapEditNote(MapEditTypeName(param));
                return;
            }
            if (m.selProp < 0 || size_t(m.selProp) >= props.size() || !props[size_t(m.selProp)].alive) return;
            const Prop p = props[size_t(m.selProp)];
            if (m.list == 2)
            {
                if (!MapEditDrawable(param)) return;
                m.selProp = MapEditRemake(size_t(m.selProp), param, p.x, p.y, p.heading, p.look);
            }
            else if (m.list == 3) m.selProp = MapEditRemake(size_t(m.selProp), p.type, p.x, p.y, p.heading, param == p.type ? 0 : param);
            MapEditKeep(size_t(m.selProp));
            return;
        }
        if (action == AOwnLook)
        {
            if (m.selProp < 0 || size_t(m.selProp) >= props.size()) return;
            const Prop p = props[size_t(m.selProp)];
            m.selProp = MapEditRemake(size_t(m.selProp), p.type, p.x, p.y, p.heading, 0);
            MapEditKeep(size_t(m.selProp));
            return;
        }
        // the selection moved a step, turned, or taken away
        Unit* u = MapEditUnit();
        const bool prop = m.selProp >= 0 && size_t(m.selProp) < props.size() && props[size_t(m.selProp)].alive;
        if (!prop && !u) return;
        if (action == ANudge) { MapEditPose(param < 2 ? 0 : 1, param % 2 ? NudgeStep : -NudgeStep); return; }
        if (action == ATurn) { MapEditPose(3, param); return; }
        if (action == APose)
        {
            static const int Steps[4] = { -15, -1, 1, 15 };
            MapEditPose(param / 10, Steps[std::clamp(param % 10, 0, 3)]);
            return;
        }
        if (action == ADelete)
        {
            if (prop) MapEditRemove(size_t(m.selProp));
            else
            {
                Die(size_t(u - units.data()), true);
                SDL_Log("Map edit: a unit taken off the battle map");
            }
            m.selProp = m.selUnit = -1;
            m.list = 0;
        }
    }

    // the selection a step along an axis: 0 x, 1 y (world units; a move Ctrl+Z undoes), 2 z (raised from the ground,
    // below it sunk), 3 yaw, 4 pitch, 5 roll (degrees). Scenery's model is made again at its new pose (TurnIob); a
    // vehicle moves and turns (yaw) only, a building moves only
    void BattleMap::MapEditPose(int axis, int step)
    {
        MapEditPanel& m = mapEdit;
        Unit* u = MapEditUnit();
        const bool prop = m.selProp >= 0 && size_t(m.selProp) < props.size() && props[size_t(m.selProp)].alive;
        if ((!prop && !u) || step == 0) return;
        if (axis <= 1)
        {
            const float dx = axis == 0 ? float(step) : 0, dy = axis == 1 ? float(step) : 0;
            if (prop)
            {
                const size_t i = size_t(m.selProp);
                moveUndo.push_back({ { DragMove{ m.selProp, props[i].x, props[i].y, -1, false, true } }, groundUndo.size() });
                PropGround(i, false);
                EditorMoveProp(i, props[i].x + dx, props[i].y + dy);
            }
            else if (u->vehicle)
            {
                moveUndo.push_back({ { DragMove{ u->id, u->x, u->y } }, groundUndo.size() });
                u->x = std::clamp(u->x + dx, 0.0f, float(land.WorldWidth() - 1));
                u->y = std::max(0.0f, u->y + dy);
                Muster(size_t(u - units.data()), int(u->x), int(u->y));
            }
            else
            {
                moveUndo.push_back({ { DragMove{ u->id, u->x, u->y, -1, true } }, groundUndo.size() });
                EditorMoveBuilding(size_t(u - units.data()), u->x + dx, u->y + dy);
            }
            if (moveUndo.size() > 200) moveUndo.erase(moveUndo.begin());
            return;
        }
        if (!prop)
        {
            if (axis == 3 && u->vehicle)
            {
                const int turn = step * 4096 / 360;
                u->heading = (u->heading + turn) & 0xFFF;
                u->drive.heading = (u->drive.heading + turn) & 0xFFF;
            }
            else MapEditNote(res.String(axis == 2 ? enginetext::MxCantRaise : enginetext::MxCantTurn));
            return;
        }
        const Prop p = props[size_t(m.selProp)];
        // (a tree's model is near enough a flat picture: turned or tipped, it's a dark box; it looks the same from
        // every side)
        const bool tree = p.tree || p.circle >= 0 || (p.type >= 0xD5 && p.type <= 0xE5) || (p.type >= 0x399 && p.type <= 0x3A9);
        if (axis >= 3 && tree) { MapEditNote(res.String(enginetext::MxCantTurn)); return; }
        auto wrap = [](int a) { return ((a % 360) + 360) % 360; };
        float z = p.z;
        int heading = p.heading, pitch = p.pitch, bank = p.bank;
        if (axis == 2) z = std::clamp(z + float(step), -400.0f, 2000.0f);
        else if (axis == 3) heading = wrap(heading + step);
        else if (axis == 4) pitch = wrap(pitch + step);
        else bank = wrap(bank + step);
        const int n = MapEditRemake(size_t(m.selProp), p.type, p.x, p.y, z, heading, pitch, bank, p.look);
        m.selProp = n;
        const Prop& now = props[size_t(n)];
        // (a sprite, a lamp, isn't turned; a model that can't be made at the pose stands as it was)
        if (axis >= 3 && (now.heading != heading || now.pitch != pitch || now.bank != bank)) MapEditNote(res.String(enginetext::MxCantTurn));
        MapEditKeep(size_t(n));
    }

    void BattleMap::MapEditSelectAt(int vx, int vy)
    {
        mapEdit.selProp = mapEdit.selUnit = -1;
        mapEdit.list = 0;
        // a vehicle's hotspot first; then whatever's drawn in front under the mouse (a building's or scenery's own
        // pixels, the frontmost first); then, as the editor's Ctrl drag finds them, a building's ground, scenery's ground
        const Unit* under = HotspotAt(vx, vy);
        if (under && under->vehicle) { mapEdit.selUnit = under->id; SDL_Log("Map edit: %s selected", MapEditTypeName(under->type).c_str()); return; }
        for (auto o = objects.rbegin(); o != objects.rend(); ++o)
        {
            if (!o->model || o->light >= 0 || (o->prop < 0 && o->unit < 0)) continue;
            if (o->prop >= 0 && (size_t(o->prop) >= props.size() || !props[size_t(o->prop)].alive)) continue;
            if (o->unit >= 0 && (size_t(o->unit) >= units.size() || units[size_t(o->unit)].vehicle || !IsBuilding(units[size_t(o->unit)]) ||
                                 units[size_t(o->unit)].health <= 0)) continue;
            const IobModel& m = o->model->model;
            const int left = o->x - IsoObject::HalfWidth(m) - scrollX, top = o->y + IsoObject::OffsetY(m) - scrollY;
            if (vx < left || vy < top) continue;
            auto pic = mapEdit.pictures.find(o->model);
            if (pic == mapEdit.pictures.end()) pic = mapEdit.pictures.emplace(o->model, m.Picture()).first;
            const IndexedImage& p = pic->second;
            const int px = vx - left, py = vy - top;
            if (px >= p.width || py >= p.height || !p.pixels[size_t(py) * size_t(p.width) + size_t(px)]) continue;
            if (o->prop >= 0) mapEdit.selProp = o->prop;
            else mapEdit.selUnit = units[size_t(o->unit)].id;
            SDL_Log("Map edit: %s selected (by its picture)", MapEditTypeName(o->prop >= 0 ? props[size_t(o->prop)].type : units[size_t(o->unit)].type).c_str());
            return;
        }
        const int wx = vx + scrollX, wy = land.ScreenYToWorldY(wx, vy + scrollY);
        if (!under || (!under->vehicle && !IsBuilding(*under)))
        {
            under = nullptr;
            double best = 1e18;
            for (const Unit& u : units)
            {
                if (u.vehicle || !IsBuilding(u) || IsFence(u.type) || u.fenceOf >= 0 || u.health <= 0) continue;
                const double r = std::max(16, Radius46(u.type)), dx = u.x - wx, dy = u.y - wy, d = dx * dx + dy * dy;
                if (d <= r * r && d < best) { best = d; under = &u; }
            }
        }
        if (under) { mapEdit.selUnit = under->id; SDL_Log("Map edit: %s selected", MapEditTypeName(under->type).c_str()); return; }
        double best = 1e18;
        for (size_t i = 0; i < props.size(); i++)
        {
            const Prop& p = props[i];
            if (!p.alive) continue;
            const double r = std::max(16, Radius46(p.type)), dx = p.x - wx, dy = p.y - wy, d = dx * dx + dy * dy;
            if (d <= r * r && d < best) { best = d; mapEdit.selProp = int(i); }
        }
        if (mapEdit.selProp >= 0) SDL_Log("Map edit: scenery %s selected", MapEditTypeName(props[size_t(mapEdit.selProp)].type).c_str());
    }

    // ---- the ground ----

    void BattleMap::MapEditDab(int vx, int vy)
    {
        Terrain& t = editTerrain;
        if (t.width <= 1 || t.heights.empty() || !editGround) return;
        const auto [wx, wy] = MapEditWorld(vx, vy);
        const int col = int((int64_t(wx) << 16) / land.Cell()), row = int((int64_t(wy) << 16) / land.Cell());
        if (col < 0 || row < 0 || col >= t.width || row >= t.height) return;
        {
            // (the world's rectangle the stroke has touched, for the 3D view: the brush's reach and a little more, the
            // slopes and the smoothing reaching the cells beside it; the texture's picture rows squashed against the world's)
            const int cell = std::max(1, land.Cell() >> 16);
            const int reach = std::max(mapEdit.radius * TexturePixels * 2, (mapEdit.radius + 2) * cell) + 2 * cell;
            MapEditPanel& d = mapEdit;
            if (!d.dirty) { d.dirtyX0 = d.dirtyX1 = wx; d.dirtyY0 = d.dirtyY1 = wy; d.dirty = true; }
            d.dirtyX0 = std::min(d.dirtyX0, wx - reach); d.dirtyX1 = std::max(d.dirtyX1, wx + reach);
            d.dirtyY0 = std::min(d.dirtyY0, wy - reach); d.dirtyY1 = std::max(d.dirtyY1, wy + reach);
        }
        const MapEditPanel& m = mapEdit;
        if (m.tab == MePaint && m.paintTool == 0)
        {
            // the texture: the sample's disc of the picture laid at each dab along the stroke
            if (m.sample < 0 || size_t(m.sample) >= m.samples.size()) return;
            const std::pair<int, int> at = MapEditPicturePoint(vx, vy);
            const int r = std::max(4, m.radius * TexturePixels);
            if (m.lastDabX > -100000 && std::abs(at.first - m.lastDabX) + std::abs(at.second - m.lastDabY) < std::max(3, r / 2)) return;
            if (!mapEdit.strokeFrom) mapEdit.strokeFrom = at;
            const auto [sx, sy] = m.samples[size_t(m.sample)];
            // each dab the sample itself, as the clone brush's C lays it; a dab every half radius along the way the
            // mouse went since the last, so a quick stroke has no gaps
            const int step = std::max(3, r / 2);
            const int fromX = m.lastDabX > -100000 ? m.lastDabX : at.first, fromY = m.lastDabX > -100000 ? m.lastDabY : at.second;
            const int n = std::clamp(int(std::hypot(double(at.first - fromX), double(at.second - fromY)) / step), 1, 200);
            for (int k = 1; k <= n; k++)
            {
                const int dx = fromX + (at.first - fromX) * k / n, dy = fromY + (at.second - fromY) * k / n;
                clones.push_back({ sx, sy, dx, dy, r });
                landmaker::CloneGround(*editGround, sx, sy, dx, dy, r);
            }
            mapEdit.lastDabX = at.first;
            mapEdit.lastDabY = at.second;
            mapEdit.strokeChanged = true;
            return;
        }
        const int R = std::max(1, m.radius);
        if (m.tab == MePaint)
        {
            // the kind of ground (the ATM's low nibble): its slope kept, water left as it is
            static const int Kinds[4] = { 0, Landscape::Impassable, Landscape::NoBuild, 4 };
            const int kind = Kinds[std::clamp(m.paintTool, 1, 3)];
            for (int y = std::max(0, row - R); y <= std::min(t.height - 2, row + R); y++)
                for (int x = std::max(0, col - R); x <= std::min(t.width - 2, col + R); x++)
                {
                    if ((x - col) * (x - col) + (y - row) * (y - row) > R * R) continue;
                    uint8_t& a = t.tiles[size_t(y) * size_t(t.width - 1) + size_t(x)];
                    if (Landscape::IsWater(a & 15)) continue;
                    a = uint8_t((a & 0xF0) | kind);
                }
            mapEdit.strokeChanged = true;
            return;
        }
        // the heights: raise, lower, flatten (to the height the stroke started on), smooth, water, land
        const std::vector<uint8_t> before = m.heightTool == 3 ? t.heights : std::vector<uint8_t>{};
        const double power = m.strength / 6.0;
        for (int dy = -R; dy <= R; dy++)
            for (int dx = -R; dx <= R; dx++)
            {
                const int x = col + dx, y = row + dy, d2 = dx * dx + dy * dy;
                if (x < 0 || y < 0 || x >= t.width || y >= t.height || d2 > R * R) continue;
                const double fall = 1.0 - std::sqrt(double(d2)) / (R + 1);
                uint8_t& h = t.heights[size_t(y) * size_t(t.width) + size_t(x)];
                int v = h;
                switch (m.heightTool)
                {
                case 0: v += int(std::lround(3 * power * fall + 0.25)); break;
                case 1: v -= int(std::lround(3 * power * fall + 0.25)); break;
                case 2: if (m.flattenTo >= 0) v += int(std::lround((m.flattenTo - v) * std::min(1.0, 0.25 * power * fall))); break;
                case 3:
                {
                    int sum = 0, n = 0;
                    for (int j = -1; j <= 1; j++)
                        for (int i = -1; i <= 1; i++)
                        {
                            const int xx = x + i, yy = y + j;
                            if (xx < 0 || yy < 0 || xx >= t.width || yy >= t.height) continue;
                            sum += before[size_t(yy) * size_t(t.width) + size_t(xx)];
                            n++;
                        }
                    if (n) v += int(std::lround((double(sum) / n - v) * std::min(1.0, 0.3 * power * fall)));
                    break;
                }
                case 4: if (fall > 0.15) v = 0; break;
                case 5: v = std::max(v, 8); break;
                default: break;
                }
                h = uint8_t(std::clamp(v, 0, 255));
            }
        // the cells about it, as the editor's keys leave them: water where all four corners are at the water's level,
        // land (type 4) where a water cell rose, each cell's slope again
        for (int y = std::max(0, row - R - 1); y <= std::min(t.height - 2, row + R); y++)
            for (int x = std::max(0, col - R - 1); x <= std::min(t.width - 2, col + R); x++)
            {
                auto H = [&](int xx, int yy) { return int(t.heights[size_t(yy) * size_t(t.width) + size_t(xx)]); };
                const int h0 = H(x, y), h1 = H(x + 1, y), h2 = H(x, y + 1), h3 = H(x + 1, y + 1);
                uint8_t& a = t.tiles[size_t(y) * size_t(t.width - 1) + size_t(x)];
                int type = a & 15;
                const bool wet = h0 == 0 && h1 == 0 && h2 == 0 && h3 == 0;
                if (wet) type = 1;
                else if (type >= 1 && type <= 3) type = 4;
                a = uint8_t(type | (wet ? 0 : landmaker::SlopeNibble(h0, h1, h2, h3, int32_t(t.heightScale ? t.heightScale : 69070)) << 4));
            }
        mapEdit.strokeChanged = true;
    }

    std::pair<int, int> BattleMap::MapEditWorld(int vx, int vy) const
    {
        // (in the 3D view the point picked there: the battle's view's point for it, back to the world, isn't quite it)
        if (walk.on && mapEdit.walkPoint) return { mapEdit.walkX, mapEdit.walkY };
        const int wx = vx + scrollX;
        return { wx, land.ScreenYToWorldY(wx, vy + scrollY) };
    }

    // the ground picture's point under a view point: the place on the ground, through the map's own heights before any
    // edit to the picture (as WriteClsAligned drapes edited ground), so a stroke on raised ground lands under the mouse
    std::pair<int, int> BattleMap::MapEditPicturePoint(int vx, int vy) const
    {
        const auto [wx, wy] = MapEditWorld(vx, vy);
        const Terrain* o = editOriginal ? &*editOriginal : nullptr;
        if (!o || o->width < 2 || o->height < 2 || !o->header[9] || o->heights.size() != size_t(o->width) * size_t(o->height))
            return { wx, vy + scrollY + land.HeightOffset() - land.TopY() - editGroundTop };
        const double cell = int32_t(o->header[9]) / 65536.0, rowStep = int32_t(o->header[10]) / 65536.0, hs = int32_t(o->header[11]) / 65536.0;
        const uint32_t mask = o->header[13] ? o->header[13] : 0xFF;
        const double u = wx / cell, v = wy / cell;
        const int w = o->width, c0 = std::clamp(int(u), 0, w - 2), r0 = std::clamp(int(v), 0, o->height - 2);
        const double fu = std::clamp(u - c0, 0.0, 1.0), fv = std::clamp(v - r0, 0.0, 1.0);
        auto H = [&](int r, int c) { return double(o->heights[size_t(r) * size_t(w) + size_t(c)] & mask); };
        const double hh = (H(r0, c0) * (1 - fu) + H(r0, c0 + 1) * fu) * (1 - fv) + (H(r0 + 1, c0) * (1 - fu) + H(r0 + 1, c0 + 1) * fu) * fv;
        return { wx, int(std::floor(v * rowStep - hh * hs)) - int32_t(o->header[12]) - editGroundTop };
    }

    void BattleMap::MapEditStrokeEnd()
    {
        mapEdit.down = false;
        if (mapEdit.strokeChanged)
        {
            RebuildGround();
            const Terrain& t = editTerrain;
            if (setup.groundEdited) setup.groundEdited(t.heights, t.tiles, CloneTail());
            SDL_Log("Map edit: a stroke of the ground (%zu clone strokes kept)", clones.size());
        }
        else if (!groundUndo.empty()) groundUndo.pop_back();        // (nothing changed: its undo isn't wanted)
        mapEdit.strokeChanged = false;
        mapEdit.strokeFrom.reset();
        mapEdit.flattenTo = -1;
        mapEdit.lastDabX = -100000;
    }

    // ---- the scenery ----

    std::vector<int> BattleMap::MapEditTypes() const
    {
        if (!setup.units) return {};
        // (made once: the maps' own types read every sector's .nsb)
        static const std::map<int, ObjOjd::UnitData>* madeFor = nullptr;
        static std::vector<int> own, all;
        if (madeFor != setup.units)
        {
            madeFor = setup.units;
            all = WarMap::SceneryTypesIn(*setup.units, res);
            own = WarMap::MapOwnSceneryTypes(*setup.units, res);
            if (own.empty()) own = all;
        }
        return mapEdit.allTypes ? all : own;
    }

    std::string BattleMap::MapEditTypeName(int type) const
    {
        if (setup.units)
            if (auto u = setup.units->find(type); u != setup.units->end())
            {
                std::string name = u->second.nameText ? res.String(u->second.nameText) : std::string();
                if (!name.empty()) return name;
                // (the scenery has no names of its own: its model's file says what it is, "cottage", "mill")
                if (const GType* g = res.FindGType(u->second.field28); g && !g->file.empty())
                {
                    std::string stem = g->file.substr(g->file.find_last_of("\\/") == std::string::npos ? 0 : g->file.find_last_of("\\/") + 1);
                    if (const size_t dot = stem.find_last_of('.'); dot != std::string::npos) stem.resize(dot);
                    for (char& c : stem) c = char(std::tolower(static_cast<unsigned char>(c)));
                    if (!stem.empty()) return stem + " (" + std::to_string(type) + ")";
                }
                return std::to_string(type) + (u->second.code.empty() ? "" : " (" + u->second.code + ")");
            }
        return std::to_string(type);
    }

    bool BattleMap::MapEditDrawable(int type) const
    {
        if (!setup.units || type == station::Type || (type >= 445 && type <= 447)) return false;
        auto u = setup.units->find(type);
        if (u == setup.units->end()) return false;
        const GType* g = res.FindGType(u->second.field28);
        return g && (g->gclass == 0 || g->gclass == 1);
    }

    BattleMap::IsoModel* BattleMap::SceneryModel(int gtype, int heading, int pitch, int bank)
    {
        heading = ((heading % 360) + 360) % 360;
        pitch = ((pitch % 360) + 360) % 360;
        bank = ((bank % 360) + 360) % 360;
        const GType* g = res.FindGType(gtype);
        if (!g || g->gclass != 1) return nullptr;
        auto m = models.find(gtype);
        if (m == models.end())
        {
            IsoModel im;
            auto file = res.LoadFile(g->file);
            if (file)
                try
                {
                    im.model = IobModel::Load(*file);
                    PackIob(im.model, gtype, false);        // (MODERN: the texture pack)
                    im.lights = IsoObject::BaseLights(im.model, sun, levels);
                    im.slot = g->paletteSlot;
                }
                catch (const std::exception&) { im = IsoModel{}; }
            m = models.emplace(gtype, std::move(im)).first;
        }
        if (m->second.model.patches.empty()) return nullptr;
        if ((!heading && !pitch && !bank) || gtype >= (1 << 18)) return &m->second;
        // (turned only: its key from the type and heading; tipped too, a key counted out for each pose asked for)
        int key = TurnedKey(gtype, heading);
        if (pitch || bank)
        {
            auto o = orientedKeys.find({ gtype, heading, pitch, bank });
            if (o == orientedKeys.end()) o = orientedKeys.emplace(std::array<int, 4>{ gtype, heading, pitch, bank }, TurnedModelKey | OrientedKey | int(orientedKeys.size())).first;
            key = o->second;
        }
        auto t = models.find(key);
        if (t == models.end())
        {
            IsoModel im;
            TurnedIob turned = TurnIob(m->second.model, heading, pitch, bank);
            if (turned.ok)
            {
                im.model = std::move(turned.made.model);
                im.lights = IsoObject::BaseLights(im.model, sun, levels);
                im.slot = m->second.slot;
                im.ownLook = m->second.ownLook;
                turnedMeshes[key] = std::move(turned.made.mesh);
                SDL_Log("Map edit: model %d turned %d degrees, pitch %d, roll %d (%zu patches)", gtype, heading, pitch, bank, im.model.patches.size());
            }
            else SDL_Log("Map edit: model %d can't be turned", gtype);
            t = models.emplace(key, std::move(im)).first;
        }
        return t->second.model.patches.empty() ? nullptr : &t->second;
    }

    int BattleMap::MapEditRemake(size_t index, int type, float x, float y, int heading, int look)
    {
        if (index >= props.size()) return int(index);
        const Prop& p = props[index];
        return MapEditRemake(index, type, x, y, p.z, heading, p.pitch, p.bank, look);
    }

    int BattleMap::MapEditRemake(size_t index, int type, float x, float y, float z, int heading, int pitch, int bank, int look)
    {
        if (index >= props.size() || !MapEditDrawable(type)) return int(index);
        const Prop old = props[index];
        RemoveProp(index);
        PlacedObject o;
        o.type = type;
        o.x = x;
        o.y = y;
        o.z = z;
        o.roll = 0;
        o.heading = heading;
        o.pitch = pitch;
        o.bank = bank;
        o.look = look;
        o.tree = old.tree && type == old.type;
        const size_t before = props.size();
        PlaceSceneryObject(o);
        if (props.size() == before)
        {
            // nothing to show: it stands again as it was
            PlacedObject back{ old.type, old.x, old.y, old.z };
            back.roll = 0;
            back.heading = old.heading;
            back.pitch = old.pitch;
            back.bank = old.bank;
            back.look = old.look;
            back.tree = old.tree;
            PlaceSceneryObject(back);
            if (props.size() == before) return int(index);
        }
        const size_t n = props.size() - 1;
        props[n].keyX = old.keyX;
        props[n].keyY = old.keyY;
        props[n].keyType = old.keyType;
        props[n].circle = old.circle;
        for (int& p : placedProps) if (p == int(index)) p = int(n);
        propMoves++;
        RekeyViews();
        return int(n);
    }

    void BattleMap::MapEditKeep(size_t index)
    {
        if (mapEdit.loading || index >= props.size() || !setup.editor) return;
        const Prop& p = props[index];
        // one the editor placed: its entry in what's kept with the sector
        for (size_t k = 0; k < placedProps.size(); k++)
            if (placedProps[k] == int(index) && k < setup.placedScenery.size())
            {
                PlacedObject& o = setup.placedScenery[k];
                o.type = p.type;
                o.x = p.x;
                o.y = p.y;
                if (o.type != station::Type) o.heading = p.heading;
                o.look = p.look;
                o.z = p.z;
                o.pitch = p.pitch;
                o.bank = p.bank;
                if (setup.sceneryPlaced) setup.sceneryPlaced(setup.placedScenery);
                return;
            }
        // one of the map's own: its record
        if (p.keyX < 0 || p.keyType <= 0) return;
        MapEditRecord* r = nullptr;
        for (MapEditRecord& e : setup.mapEdits)
            if (e.was == p.keyType && e.keyX == p.keyX && e.keyY == p.keyY) { r = &e; break; }
        if (!r) { setup.mapEdits.push_back({ p.keyType, p.keyX, p.keyY }); r = &setup.mapEdits.back(); }
        r->removed = !p.alive;
        r->type = p.type;
        r->x = int(p.x);
        r->y = int(p.y);
        r->heading = p.heading;
        r->look = p.look;
        r->z = int(std::lround(p.z));
        r->pitch = p.pitch;
        r->bank = p.bank;
        if (setup.mapEdited) setup.mapEdited(setup.mapEdits);
    }

    void BattleMap::MapEditRemove(size_t index)
    {
        if (index >= props.size() || !props[index].alive) return;
        RemoveProp(index);
        propMoves++;
        for (size_t k = 0; k < placedProps.size(); k++)
            if (placedProps[k] == int(index))
            {
                placedProps.erase(placedProps.begin() + std::ptrdiff_t(k));
                if (k < setup.placedScenery.size()) setup.placedScenery.erase(setup.placedScenery.begin() + std::ptrdiff_t(k));
                if (setup.sceneryPlaced) setup.sceneryPlaced(setup.placedScenery);
                SDL_Log("Map edit: placed scenery taken away");
                return;
            }
        MapEditKeep(index);     // (not alive: kept as removed)
        SDL_Log("Map edit: the map's own scenery taken away");
    }

    void BattleMap::ApplyMapEdits()
    {
        if (setup.mapEdits.empty() || !setup.units) return;
        mapEdit.loading = true;
        int applied = 0;
        for (const MapEditRecord& r : setup.mapEdits)
            for (size_t i = 0; i < props.size(); i++)
            {
                const Prop& p = props[i];
                if (!p.alive || p.keyType != r.was || p.keyX != r.keyX || p.keyY != r.keyY) continue;
                applied++;
                if (r.removed) { RemoveProp(i); break; }
                if (r.type != p.type || r.heading != p.heading || r.look != p.look || r.z != int(std::lround(p.z)) || r.pitch != p.pitch || r.bank != p.bank)
                    MapEditRemake(i, r.type, float(r.x), float(r.y), float(r.z), r.heading, r.pitch, r.bank, r.look);
                else if (int(p.x) != r.x || int(p.y) != r.y)
                {
                    PropGround(i, false);
                    EditorMoveProp(i, float(r.x), float(r.y));
                }
                break;
            }
        mapEdit.loading = false;
        propMoves++;
        RekeyViews();
        SDL_Log("Map edit: %d of the sector's %zu changes to its scenery made", applied, setup.mapEdits.size());
    }
}
