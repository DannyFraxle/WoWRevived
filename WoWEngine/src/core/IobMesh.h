// MODERN (round 547, V034-PLAN.md Phase 4): a building's IOB as a 3D mesh, for the 3D views (Walk about).
//
// An IOB is pre-drawn: its picture is patches, each drawn at its own offset from the building's point. Its points
// (header 0x02, int16 x / y / z, y the model's height, up negative) are a real 3D mesh, and each patch is one triangle
// of it: the three indices the game lights the patch by (its "normals") name its corners too. One affine map of the
// points lands every patch where it's drawn (fitted here to each patch's pixel box, a few rounds of least squares),
// and that map is the battle map's own view (screen x = x, y = 0.707 y - 0.691 height) after a rotation and a scale.
// From the picture alone a model can't be told from its mirror along the view; the model's y axis is its height,
// which picks the upright one. So each patch becomes a triangle standing in the world, textured by its own pixels
// (the corners' places in the picture are the fit's), and seen from the game's angle it is the picture again.
// The faces the game's camera never saw have no patch, so a building turned round shows no back (yet). See
// docs/WALKABOUT.md and DECISIONS.md ("After round 546", round 547); tools/iob_fit.py is the same in Python.
#pragma once
#include "core/Models.h"
#include "core/WofMesh.h"
#include <string>
#include "core/Sprite.h"
#include <array>
#include <limits>
#include <vector>

namespace wow
{
    struct IobMesh
    {
        bool ok = false;            // fitted well enough to stand for the picture
        // (BoxIobMesh) a box: its faces cut across the patches, so a 3D view lights it as the battle drew the picture
        // (the owner: "strange brighter top parts", its roof lit from the sun over the front's top storey)
        bool box = false;
        double rms = 0;             // how far the patches' boxes are from the fitted triangles', in pixels
        double scale = 0;           // world units for one of the model's own
        // (the owner: buildings "at an angle") the model's own up (its -y) in the world as the fit turned it, a unit
        // vector: the picture's camera leaves it leaning from (0, 0, 1), which a 3D view can stand back upright
        double up[3] = { 0, 0, 1 };
        // the same fit with the model's height (its -y) held upright, only turned about it and scaled (the corners'
        // lx, ly, lz): level when the picture fits that (its x not moved by the model's height, its y and depth
        // agreeing with one turn); levelFit how far the fit's own map is from it, as a part of its scale
        bool level = false;
        double levelFit = 1;
        double levelTurn = 0;       // the degrees up was turned about the model's across to centre its plan
        double planAxes[4] = {};    // (diagnostic) the model's x and z in the level plan: degrees from east, length
        // the picture the faces sample: every patch drawn, 0 see-through, each see-through pixel beside a drawn one
        // filled from it (twice), so the fit's pixel or two of slack never opens a crack
        IndexedImage picture;
        // one face for each patch with three known points (patch: which), each corner a world offset from the
        // ground point under the building's screen point (x east, y south, z up) and its place in the picture
        struct Corner { double x = 0, y = 0, z = 0, u = 0, v = 0, lx = 0, ly = 0, lz = 0; };
        // patch -1: a face of a replacement model (IobMeshFromPieces), lit from its own slope rather than a patch's
        // kind: 0 the picture's own (round 548 also made 1 mirrored backs and 2 closing walls; taken out in round 550)
        struct Face { int patch = 0; std::array<Corner, 3> c; int kind = 0; };
        std::vector<Face> faces;
    };

    // halfWidth and offsetY: where the game draws the patches from the object's screen point (IsoObject::HalfWidth,
    // OffsetY): the picture's patch (0, 0) at (x - halfWidth, y + offsetY)
    // centre: the plan centred on the object's point (scenery; not the parts of a unit's building, whose point is the
    // whole one's)
    IobMesh BuildIobMesh(const IobModel& m, int halfWidth, int offsetY, bool centre = true);
    // (the owner: "for the buildings that are too badly broken ... make a basic building model to replace them and
    // use the textures from the old model") a box standing where the picture is, the picture laid on it as the
    // game's view sees it: its roof and front the picture's own, its back and sides the front's walls again (the
    // picture's see-through pixels cut out). Its faces are patch -1 (lit from their slope); ok unless no picture.
    IobMesh BoxIobMesh(const IobModel& m, int halfWidth, int offsetY);
    // (diagnostic, WOWENGINE_WALK_LIGHTS) which patch the game's drawing leaves each of the mesh's picture's pixels
    // to (the last drawn there), -1 none: as the picture's own rows and columns
    // (and the picture's pixel (0, 0) as the patches' own place, minX / minY: where IsoObject::Draw puts it)
    std::vector<int> IobPictureOwners(const IobModel& m, const IobMesh& mesh, int* minX = nullptr, int* minY = nullptr);


    // Replacement models (round 547, the owner: "if we make overridding IOBS with OBJS easy as the OBJ format is
    // already supported for WOF replacements it should be simple"; docs/MODELS.md). The OBJ is in world units from
    // the ground point under the building's screen point, its y up (x east, y up, z south: OBJ's own way, so a 3D
    // tool shows it standing), its texture places across the IOB's picture (the texture pack's PNG for it, which
    // wowdump --textures writes): ExportIobObj writes a fitted mesh so, one point for each of the model's points.
    bool ExportIobObj(const IobModel& m, const IobMesh& mesh, const std::string& mtlName, const std::string& texture,
                      std::string& obj, std::string& mtl);
    // every triangle of every piece read (ParseObj / ParseGltf) as a face over the IOB's picture; not ok if there's
    // none (why in warnings)
    IobMesh IobMeshFromPieces(const IobModel& m, const std::vector<MeshPiece>& pieces, std::vector<std::string>& warnings);
}
