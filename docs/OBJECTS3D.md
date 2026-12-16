# Plan: real textured 3D objects in the map editor, with click to replace, edit, delete and add

## Goal

In the 3D map view, draw scenery objects as real textured 3D meshes built from their IOB files and palette, instead of flat cards. Let the user click an object to select it, replace it with another model, edit its rotation and height, delete it, and add a new one at the point clicked.

## What exists today, verified in the code

**Rasteriser is flat colour only.** `WoWEdit/Raster3D.cs`. Depth buffer is `float[] depth` (line 17). One primitive, `Triangle(p0, p1, p2, col, cx, cy, cz, yaw, pitch, fov, near)` (line 88). Scanline fill is `Raster` (line 97), depth test at line 125 writes `depth[idx] = inv` and `colour[idx] = col`. No texture sampling anywhere. This is the central gap.

**IOB has geometry but no render mesh with UVs.** `WoWViewer/IOBDecoder.cs`. `IobModel` carries `BspPlanes` (int16 world-unit vertices), `Normals`, `Faces` (V0,V1,V2), and `Patches` (per-patch `ScreenX`, `ScreenY`, `WByte`, `HByte`, `ColourMode`). `ToObj` (line 441) builds collision geometry two ways: FULL-XYZ uses `BspPlanes` verbatim for buildings with real X/Z variation (CON_MAIN, LONDST); NORMAL-DERIVED reconstructs XZ from normals for radial buildings (LIGHTHSE) at a pixel-to-world scale the file itself flags as uncalibrated, about 12.3 px/unit estimated. Neither mode produces texture coordinates. The texture is a palette-indexed atlas rendered by `RenderTextureAtlas` (line 307) against BM.PAL. The only mesh-to-atlas link is the per-patch screen rectangle.

**Sprite cache already renders the real picture.** `WoWEdit/SpriteCache.cs`. `Get(type)` walks type to `units[type].GType` to `gtypes[GType]` to the IOB file, parses with `IobDecoder.Parse`, returns `IobDecoder.RenderTextureAtlas(model, pal)`, cached per type. The real bitmap for every scenery type is already in hand.

**3D view draws flat cards and flat shapes.** `WoWEdit/MapView3D.cs`. `DrawObjects` draws two flat triangles of a card turned by yaw, gold tint when selected, or calls `DrawShape` for a replacement box or prism. It applies yaw only; pitch and roll are ignored. `Pick` selects by screen distance within a radius. `OnMouseDown` selects on left click and begins an object drag. `SelectedIndex` and `SelectionChanged` are exposed. `ScreenToGround` and `ScreenToWorld` exist for ground projection.

**Document and form already support add, remove, swap and numeric edit.** `WoWEdit/MapDocument.cs`. `MapObject` has Type, X, Y, Z, Yaw, Pitch, Roll, NudgeX, NudgeY, Replacement, UseReplacement, plus `Add(type, x, y)` and `RemoveAt(index)`. `WoWEdit/MainForm.cs` has `typeBox` (0 to 700, default 230), `addButton`, `removeButton`, `swapButton`, `nudgeButton`, and yaw, pitch, roll, z numeric boxes wired through `rotationBox_Changed`. `FillRotationBoxes` reads them back. `addButton_Click` (line 349), `removeButton_Click` (line 365), `swapButton_Click` (line 382) exist.

## The steps, in order

### Step 1: textured triangles in the rasteriser

File: `WoWEdit/Raster3D.cs`.

Add a primitive next to `Triangle` (line 88), for example `TriangleTex(p0, p1, p2, u0, v0, u1, v1, u2, v2, texture, cx, cy, cz, yaw, pitch, fov, near)`. It projects the three vertices the same way `Triangle` does, then in `Raster` (line 97) interpolates the UV pair across the triangle with the barycentric weights already computed for depth, samples the texture at that UV, and writes that pixel instead of the flat `col`. Keep the depth test at line 125 unchanged so textured objects occlude correctly. Pass the texture as a `uint[]` of ARGB pixels built once from the bitmap, so sampling is a direct array read, not a per-pixel `Bitmap.GetPixel`. This is the one change everything else depends on.

Note on correctness: affine UV interpolation is faster but skews on perspective. If close-up objects need it, interpolate UVs perspective-correct (divide by depth, interpolate, divide back) in the same fill loop. Start affine, upgrade only if skew is visible.

### Step 2: build a textured mesh per IOB type

File: new `WoWEdit/IobMeshBuilder.cs`, or a method on `SpriteCache.cs`.

For each scenery type, resolve the IOB as `SpriteCache` does, parse it, then build a mesh and a UV map:

- Detect FULL-XYZ versus NORMAL-DERIVED exactly as `ToObj` does at line 441, by scanning `BspPlanes` for non-trivial X or Z variation. Use `BspPlanes` vertices for FULL-XYZ; reconstruct from `Normals` for radial buildings, accepting the uncalibrated scale and marking it for later calibration.
- Take triangles from `Faces`.
- Derive UVs from the atlas. Each `PatchInfo` gives a screen rectangle (`ScreenX`, `ScreenY`, width, height) in the atlas. For each face, find the patch whose rectangle its screen position falls in and map the face's vertices to that rectangle's UV bounds. This is approximate because the format stores no per-vertex UVs, but it is the same mapping the engine's renderer uses to place patches.
- Store as a vertex array, a face index array, and a UV array, cached per type so a model used by many objects is built once.

### Step 3: draw the textured mesh in the 3D view

File: `WoWEdit/MapView3D.cs`, in `DrawObjects`.

Replace the two flat card triangles with the textured mesh from step 2 when one exists. Apply full rotation, yaw, pitch and roll, by composing the three rotations about the object's base before translating to its world position. Keep the existing fallbacks in order: textured mesh if available, else flat card, else replacement shape from `DrawShape`. For the selected object, draw a wireframe outline around its screen bounds rather than tinting the textured face.

### Step 4: place add at the point clicked, not the panel centre

File: `WoWEdit/MainForm.cs`, `addButton_Click` (line 349).

Current code places the new object at `mapView.Width / 2`, using panel pixels as map coordinates, which is wrong in the 3D view. Route it through the active view's ground projection instead. Expose a public method on `MapView3D` that returns the world position at the last cursor location or the map centre, and use that for the new object's X and Y. Land it on the terrain via the view's `GroundHeightAt`.

### Step 5: click to replace, choosing which model

Files: `WoWEdit/MainForm.cs`, `WoWEdit/ReplacementModels.cs`.

The swap button only toggles `UseReplacement`, flipping between the object's own picture and the default shape for its type. Extend it so clicking replace opens a choice: the object's own picture, or any scenery type that has a mesh. Store the choice in `MapObject.Replacement` (already present, an index into the replacement table) and have `DrawObjects` draw the chosen type's mesh. This turns replace into "put any other model here".

### Step 6: click to edit and delete

Files: `WoWEdit/MainForm.cs`, `WoWEdit/MapView3D.cs`.

Edit already works through the numeric boxes (`rotationBox_Changed` writes yaw, pitch, roll, z; `FillRotationBoxes` reads them back). Delete already works through `removeButton_Click` (`current.RemoveAt(index)`, then clear selection). Both are wired for the 3D view. Confirm the 3D view's `SelectionChanged` event drives `ShowProperties` so a click in the 3D view fills the panels.

## What makes this harder than it looks

**The IOB format has no render mesh with texture coordinates.** This is the hard part. `ToObj` builds collision geometry, not a shaded render mesh, and produces no UVs. Radial buildings are reconstructed from normals at a scale the file flags as about 12.3 px/unit estimated, so their proportions will be approximate until that scale is calibrated against a known building. The UV mapping in step 2 is derived from patch screen rectangles, not stored, so it is an approximation of the engine's patch placement, not a faithful per-vertex map. Expect FULL-XYZ buildings to look right and radial buildings to need a scale correction pass.

**The rasteriser has no texture path at all.** Step 1 is new machinery, UV interpolation and texture sampling inside the scanline fill, and it must keep the depth buffer working so textured objects sort correctly against the ground and each other. Perspective correction is extra work in the same loop.

**Rotation is only partly applied today.** `DrawObjects` uses yaw only; pitch and roll are stored but ignored. Step 3 must compose all three rotations about the object's base.

**Performance.** Every textured mesh is many triangles sampled per pixel in software, no GPU. A sector with hundreds of objects per frame will be slow. The caches in steps 1 and 2 help, but expect to add frustum culling or a draw-distance limit in `DrawObjects` if a busy sector stutters.

**The add placement bug.** `addButton_Click` uses panel pixels as map coordinates, so a new object lands at the wrong world spot in the 3D view. Step 4 fixes it through the view's ground projection.

## Order and dependencies

Step 1 first, because everything samples through it. Step 2 second, because the view needs meshes to draw. Step 3 to put them on screen. Steps 4, 5 and 6 are the interface work once meshes render: place at cursor, choose replacement, edit and delete. Steps 5 and 6 are smaller because the document and form already carry the fields and the add, remove and numeric edit paths.