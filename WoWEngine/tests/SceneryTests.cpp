// The scenery list (dat\<sector>.nsb, core/Scenery.cpp): the file's layout, its per type extras, and
// that a list read and written with nothing changed comes back byte for byte the same.
#include "Test.h"
#include "core/Scenery.h"
#include <vector>

using namespace wow;

namespace
{
    void Put(std::vector<uint8_t>& b, uint32_t v)
    {
        for (int k = 0; k < 4; k++) b.push_back(uint8_t(v >> (8 * k)));
    }
    std::vector<uint8_t> MakeList(const std::vector<SceneryObject>& objects)
    {
        std::vector<uint8_t> b;
        Put(b, 0);
        Put(b, 0x4C4F4D42);            // BMOL
        Put(b, uint32_t(objects.size()));
        for (const SceneryObject& o : objects)
        {
            Put(b, uint32_t(o.type));
            Put(b, uint32_t(o.x));
            Put(b, uint32_t(o.y));
            if (o.type >= 0xCF && o.type <= 0xD4) Put(b, uint32_t(o.extra[0]));
            else if (o.type >= 445 && o.type <= 447) for (int e : o.extra) Put(b, uint32_t(e));
            else if (o.type == 59) Put(b, uint32_t(o.extra[0]));
        }
        return b;
    }
}

// the layout the file's own save has (WObjectList 0x47D240): the header, then each object with its
// type's extras, read back the same
TEST("scenery: the file's layout, its extras, and the list read back the same")
{
    std::vector<SceneryObject> list;
    auto add = [&](int type, int x, int y) { SceneryObject o; o.type = type; o.x = x; o.y = y; list.push_back(o); };
    add(0xD5, 100, 200);                       // a tree: no extras
    SceneryObject circle; circle.type = 0xCF; circle.x = 300; circle.y = 400; circle.extra[0] = 12345;
    list.push_back(circle);                    // a tree circle: a u32 seed
    SceneryObject bridge; bridge.type = 445; bridge.x = 500; bridge.y = 600;
    bridge.extra[0] = 480; bridge.extra[1] = 590; bridge.extra[2] = 520; bridge.extra[3] = 610;
    list.push_back(bridge);                    // a bridge: x, y and the two ends
    SceneryObject station; station.type = 59; station.x = 700; station.y = 800; station.extra[0] = 105;
    list.push_back(station);                   // a station: a heading in degrees

    const std::vector<uint8_t> bytes = MakeList(list);
    const std::vector<SceneryObject> back = LoadScenery(bytes);
    CHECK_EQ(back.size(), list.size());
    CHECK_EQ(back[0].type, 0xD5);
    CHECK_EQ(back[0].x, 100);
    CHECK_EQ(back[0].y, 200);
    CHECK_EQ(back[1].type, 0xCF);
    CHECK_EQ(back[1].extra[0], 12345);         // the circle's seed
    CHECK_EQ(back[2].type, 445);
    CHECK_EQ(back[2].extra[0], 480);
    CHECK_EQ(back[2].extra[1], 590);
    CHECK_EQ(back[2].extra[2], 520);
    CHECK_EQ(back[2].extra[3], 610);
    CHECK_EQ(back[3].type, 59);
    CHECK_EQ(back[3].extra[0], 105);           // the station's heading

    // written back by the engine's own writer, and read again: the same list
    const std::vector<SceneryObject> again = LoadScenery(WriteScenery(list));
    CHECK_EQ(again.size(), list.size());
    for (size_t i = 0; i < list.size(); i++)
    {
        CHECK_EQ(again[i].type, list[i].type);
        CHECK_EQ(again[i].x, list[i].x);
        CHECK_EQ(again[i].y, list[i].y);
        for (int k = 0; k < 4; k++) CHECK_EQ(again[i].extra[k], list[i].extra[k]);
    }
}

// a list read and written with nothing changed comes back byte for byte the same
TEST("scenery: a list read and written with nothing changed is byte for byte the same")
{
    std::vector<SceneryObject> list;
    SceneryObject o; o.type = 0x2C0; o.x = 10; o.y = 20; list.push_back(o);
    SceneryObject c; c.type = 0xD2; c.x = 30; c.y = 40; c.extra[0] = 7; list.push_back(c);
    SceneryObject b; b.type = 446; b.x = 50; b.y = 60; b.extra[0] = 44; b.extra[1] = 55; b.extra[2] = 56; b.extra[3] = 66; list.push_back(b);

    const std::vector<uint8_t> bytes = WriteScenery(list);
    const std::vector<SceneryObject> back = LoadScenery(bytes);
    const std::vector<uint8_t> again = WriteScenery(back);
    CHECK_EQ(back.size(), list.size());
    for (size_t i = 0; i < list.size(); i++)
    {
        CHECK_EQ(back[i].type, list[i].type);
        CHECK_EQ(back[i].x, list[i].x);
        CHECK_EQ(back[i].y, list[i].y);
        for (int k = 0; k < 4; k++) CHECK_EQ(back[i].extra[k], list[i].extra[k]);
    }
    CHECK(again == bytes);
}

// a file that is not a BMOL list throws
TEST("scenery: a file with no BMOL list throws")
{
    std::vector<uint8_t> bad = { 0, 0, 0, 0, 1, 2, 3, 4 };
    bool thrown = false;
    try { LoadScenery(bad); } catch (const std::exception&) { thrown = true; }
    CHECK(thrown);
}
// (the map edit panel, docs/BATTLEMAP.md "The map edit panel") placed scenery keeps its heading and 3D look as named
// words after its numbers, so a line an older engine wrote reads as it did, and the old reading of a new line still
// finds its type and place
TEST("scenery: placed scenery's heading and look, and the map's own scenery's changes, read back")
{
    std::vector<PlacedObject> placed(3);
    placed[0].type = 238; placed[0].x = 100; placed[0].y = 200; placed[0].heading = 45; placed[0].look = 240;
    placed[1].type = 59; placed[1].x = 300; placed[1].y = 400; placed[1].extra[0] = 90;
    placed[2].type = 0xD5; placed[2].x = 7; placed[2].y = 8;
    const auto back = ParsePlacedScenery(PlacedSceneryText(placed));
    CHECK(back.size() == 3);
    CHECK(back[0].type == 238 && int(back[0].x) == 100 && int(back[0].y) == 200 && back[0].heading == 45 && back[0].look == 240);
    CHECK(back[1].type == 59 && back[1].extra[0] == 90 && back[1].heading == 0 && back[1].look == 0);
    CHECK(back[2].type == 0xD5 && back[2].heading == 0 && back[2].look == 0);
    // a line from before: no words
    const auto old = ParsePlacedScenery("238 10 20\r\n");
    CHECK(old.size() == 1 && old[0].heading == 0 && old[0].look == 0);

    std::vector<MapEditRecord> records(2);
    records[0] = { 238, 500, 600, false, 241, 510, 590, 90, 0 };
    records[1] = { 0xD6, 50, 60, true };
    const auto edits = ParseMapEdits(MapEditText(records) + "; a note\r\nnonsense\r\n0 1 2 remove\r\n5 1 2 set 0 3 4\r\n");
    CHECK(edits.size() == 2);
    CHECK(edits[0].was == 238 && edits[0].keyX == 500 && edits[0].keyY == 600 && !edits[0].removed);
    CHECK(edits[0].type == 241 && edits[0].x == 510 && edits[0].y == 590 && edits[0].heading == 90 && edits[0].look == 0);
    CHECK(edits[1].was == 0xD6 && edits[1].keyX == 50 && edits[1].keyY == 60 && edits[1].removed);
}

TEST("scenery: placed scenery's height, pitch and roll, and the map's own scenery's, read back; older lines read as 0")
{
    std::vector<PlacedObject> placed(2);
    placed[0].type = 238; placed[0].x = 100; placed[0].y = 200; placed[0].z = 30; placed[0].heading = 15; placed[0].pitch = 345; placed[0].bank = 7;
    placed[1].type = 240; placed[1].x = 1; placed[1].y = 2; placed[1].z = -12;
    const auto back = ParsePlacedScenery(PlacedSceneryText(placed));
    CHECK(back.size() == 2);
    CHECK(int(back[0].z) == 30 && back[0].heading == 15 && back[0].pitch == 345 && back[0].bank == 7);
    CHECK(int(back[1].z) == -12 && back[1].pitch == 0 && back[1].bank == 0);

    std::vector<MapEditRecord> records(2);
    records[0] = { 234, 2911, 4705, false, 234, 2911, 4705, 30, 0, 30, 15, 345 };
    records[1] = { 252, 10, 20, false, 252, 11, 21, 0, 0 };
    const std::string text = MapEditText(records);
    CHECK(text.find("30 0 30 15 345") != std::string::npos);     // (the three only when set)
    const auto edits = ParseMapEdits(text + "238 5 6 set 238 7 8 90 0\r\n");
    CHECK(edits.size() == 3);
    CHECK(edits[0].z == 30 && edits[0].pitch == 15 && edits[0].bank == 345 && edits[0].heading == 30);
    CHECK(edits[1].z == 0 && edits[1].pitch == 0 && edits[1].bank == 0 && edits[1].x == 11);
    CHECK(edits[2].heading == 90 && edits[2].z == 0 && edits[2].pitch == 0 && edits[2].bank == 0);
}
