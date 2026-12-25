# Walk about: the battle map in first person (begun in update 326)

The owner (after update 325): "some fun little renders and some trickery and first person exploration ... a pause to
video record mode, and a Doom-like gameplay enabler to unit control, in theory a mod layer ... at first just a fun
pause and walk about the battle map, then more complicated steps." This is the first step: a Modern option,
`[Modern] "Walk about"` (off by default, so the game stays 1:1), single player only.

## Using it

On the battle map, **F8** pauses the battle and puts you on the ground in the middle of the view. **Arrows** or
**W / S** walk and turn, **A / D** (or , and .) step aside, **Page Up / Page Down** rise and fall, **+ / -** look up
and down, **Home** levels the view, **O** flies (on and slowly round: for filming), **Shift** goes faster, **F8** or
**Escape** goes back to the battle exactly where it was. Nothing in the battle moves or changes while you walk.

For renders and films: `WOWENGINE_WALK="x,y,eye,angle,pitch,fly"` in the environment starts the walk there (world
units; degrees, 270 looking up the map; screen rows; 1 to fly), and `--frames <folder>` saves every update's
picture (docs/TRAILER.md), so

    WOWENGINE_WALK="2584,3200,140,270,-30,1" WoWEngine <game> --skirmish "v1 seed=4F2A-91C3-0000-2 kind=battle hour=12" \
        --screenshot last.bmp "wait:120,f8" --ticks 300 --frames frames/

films the battle's own view for four seconds, then ten seconds of flying over it (update 326's film was made so).

(Round 632) Every key above can be changed on Game Options, Keys, "Walk about's keys" (the [Keys] rows "Walk forward",
"Walk turn left" and so on); F8 is the battle map's "Battle walk about" and F9 its "Battle hide the HUD". (Round 633) Escape, Shift
and Ctrl move with the Keys menu's Every key pages, as every other key does.

## How it works (the trick)

The battle map has no 3D scene: the land is height cells drawn from one angle, buildings are pictures drawn from that
angle, vehicles are models seen from it (BATTLEMAP.md). So the engine's own renderer draws the whole battlefield
twice from its usual angle, into pictures the size of the map: once with only the ground, once with everything (fog
and lights left out of both). Then:

- **the ground**: every 2 world units, the land's height (the landscape's own) and its colour where the ground
  picture shows that point (the iso projection: screen y = 0.707 y - 0.691 height);
- **what stands**: the pixels where the two pictures differ, in connected pieces; each piece stands on one line of
  the ground, where its lowest pixel meets the land, and each of its columns is stacked upward from there, a screen
  row being 1 / 0.691 of a world unit of height. So every building, tree, tripod and vehicle becomes a flat cut-out
  facing the way the original camera looked: the trick the sprite games of the early 1990s used;
- **the view**: each screen column a ray over that height map, front to back, filling each column upward from the
  last row drawn (the landscape renderers of the same years), the cut-outs drawn where they rise above the ground,
  a haze toward the distance and a sky by the hour's light.

`src/battlemap/Walk.cpp`; the pictures are made once, when F8 is pressed (a second or so for a large map).

**From above (round 544, the owner: "I think it really just needs pan with a key combo to rotate maybe or something
like that")**: Shift+F8, or V while walking, puts the same camera round a point of the ground (`Walk::orbit`: the
point, a distance along the ground, a tilt, 44 degrees the original's own, and a turn, 270 its own way): arrows or
W A S D pan, Ctrl+Left / Right or Q / E turn round the point, Ctrl+Up / Down tilt, + / -, the wheel or Page Up / Down
come closer, Home the original's way, V back on foot. The horizon is put so the point is the screen's middle (the
eye as far over it as the tilt says); the rays step 1.5 units from above (2-unit cells: none stepped over) and keep
a column's rows drawn by nearer things (from above the ground behind used to paint over a standing thing's foot).
Round 544 also stands each column of a standing thing where it meets the ground (its own lowest pixel), not on the
lowest line of all the touching things it belongs to: a base and its trees no longer stand far off or float, and a
building's two faces stand along its footprint. Seen the original's way it looks as the battle does; turned, the
cut-outs thin, until the buildings are models (V034-PLAN.md Phase 4).

**Drawn in 3D (round 545, after the owner's "just in your screenshots it look very jagged is all")**: [Modern]
"Walk about drawing" (1; 2, the default since round 546, the same with the units as models below; 0 the cut-outs above) draws the same scene with a real 3D renderer
(src/core/Raster3D: triangles with a depth buffer, textures sampled smoothly, the picture drawn at twice its size
and averaged down). The ground is a mesh with a corner every 16 world units at the land's own height, painted with
the captured ground picture; each unit and prop is captured alone as F8 is pressed (its shadow left out), cropped,
and drawn as a picture standing on its foot and turned to face the camera, one pixel a world unit. Nearer things hide
further ones by depth, so nothing paints over what's in front, and nothing is jagged. A new picture is drawn only when
the camera moves (about 0.1 s in software); the battle is paused while you look. The pictures face you, so from any
side they show the game's own face: the vehicles and tripods as their WOF models come next, then the buildings as
their IOB models made clean.

**The units as models (round 546)**: with "Walk about drawing" 2 (the default) every unit with a 3D model (the
machines, guns, tripods, the HQ's model parts) is drawn as that model instead of a picture: its pieces as the battle
last posed them, each face lit as the battle lights it (WofInstance::Faces) and its 8-bit texture read through the
battle's own shade table for it (each side's tint included), sampled smoothly inside the face's own texels and its
light blended between the table's levels. Faces aren't culled, so a model is solid from any side. Buildings, trees
and the rest of the scenery are still upright pictures; they're next, as their IOB models made clean.

**The buildings as models (round 547)**: with "Walk about drawing" 3 (the default) every building and piece of
scenery whose IOB model fits its picture is drawn as that model: its points placed by the fit (core/IobMesh) so
that from the game's angle it's exactly the picture, each patch a triangle textured from the picture and lit with
the game's own light for it. The backs, which the game never drew, are open. A texture pack's OBJ of the building
replaces it (MODELS.md "Buildings"). Trees, the red weed and some of Parliament's and the Abbey's parts stay
pictures.

**On the graphics card (V034-PLAN.md 4.3, the GPU's drawing, step 1)**: [Modern] "Walk about GPU" 1 draws the same
scene through SDL_GPU (src/platform/Gpu3D: Vulkan, else Direct3D 12), the same calls as the software's
(r3d::Painter) and the same picture back. The shaders (src/platform/shaders/Walk3D.hlsl, made into SPIR-V and DXIL
by tools/build_shaders.py and kept as bytes in Walk3DShaders.h, so a build needs no shader compiler) take each
pixel's four texels by hand from storage buffers as Sample() does, the 8-bit faces through the shade table's two
levels, and keep the software's depth (1 / distance less the bias). The picture is drawn off the screen at twice
the size, read back and averaged down as the software's, so the marks, the sight and the HUD go over it as before.
The pictures sent to the card are kept there until the scene's pictures are made again (walk.gpuGen). Where there's
no device, or anything on it fails, the software draws. Not yet on macOS (Metal's shaders still to come).
tests/GpuTests.cpp (wowgputest, `ctest -R gpu`) draws one scene of every kind both ways from four cameras: on
Vulkan and Direct3D 12 the two differ in about 0.001% of pixels (the rasterisers' edge rules), and the card's
picture takes about 1 ms where the software's takes 5-23 ms. In a real battle (sector 12's skirmish, 1280 x 800
drawn at 2560 x 1600, about 207,000 triangles) flying over it: 21 ms a picture on Vulkan against 145 ms in software,
of which the scene's making on the CPU is 11 ms, the GPU 4 ms and the read back 5 ms (WOWENGINE_WALK_TIME logs these). WOWENGINE_WALK_GPU turns it on without the setting,
WOWENGINE_WALK_COMPARE draws the software's picture as well and logs the difference, WOWENGINE_GPU_DRIVER picks
the driver (vulkan, direct3d12).

**Only what's in view**: each group of the kept scene is held as runs of triangles with a box round each (a square of
the map up to 512 units across; the ground is added a tile at a time), and a run wholly outside the camera's view or
past the reach isn't drawn (Gpu3D.cpp Bound / Seen). Runs keep the order they were added in, so the picture is
unchanged: two camera views of a skirmish, 320 frames each, matched pixel for pixel with it off, and about 807,000
triangles a frame became 59,000-80,000. WOWENGINE_WALK_NOCULL draws everything, to compare.

**At the monitor's rate (V034-PLAN.md 4.3, step 2)**: the scene stays on the card in the world's own units, in two
layers: Static (the ground, the buildings and scenery, sent again only when one of them goes) and Dynamic (the units
and effects, sent again at each update of the running battle). The camera goes each frame as the shaders' uniforms;
a standing picture turns to face it in the vertex shader, and each triangle past the software's reach is left out
there by its own point, so the picture is still the software's (WOWENGINE_WALK_COMPARE: across 431 frames of a
flight and the running battle, the worst frame 0.004% of pixels off). With "Walk about GPU" on as the game starts,
the window itself is the card's (Video::Presenter): each frame the game's canvas is sent and drawn over the 3D view,
which shows wherever the canvas has the key colour (gpu3d::Painter::Key, 0x5A01FE02: the canvas's unused top byte
part of it, so nothing the game draws is it); the HUD, the marks and the menus go over it as before. Every frame is
drawn at the monitor's rate: main gives the frame's place between the last two updates (gpu3d::frameAlpha), the
camera is drawn that far between its pose at the update before and now (BlendPose, as the glides), and each unit's
pictures and model faces between where they were and are (matched by unit, in order; a unit whose face count changed,
and the effects, drawn where they are), a frame behind the battle. Tried on the demo battle 2R26 at 1280 x 800 on a
144 Hz screen: paused, 144 frames a second. The battle running, the units' remaking on the CPU takes about 18-22 ms
an update (half the 13 unit pictures captured through the battle's own drawing, half the model units posed), which
at every update held the frames to about 24 a second; so (the owner: "dont speed anything up just interpolate to fit
the fps") with the window the card's they're made again only every `every` updates, as many as keep the remaking to
an eighth of each second (its time averaged, logged as it changes), and the frames between draw the units between
the last two remakings, (updates since + the frame's place) / every of the way, the units up to `every` updates
behind the battle, a frame missed at each remaking. The 13 pictures were the laser fences (type 455, the fence
itself, not its posts): nothing of their own in the battle's view, so each capture was empty. Now a unit with
nothing of its own isn't captured, and the fences' wires are drawn in 3D (WalkWires: DrawWires' lines from each
finished post to the one before, each end its rows above the ground at HeightPerRow a row, a thin upright strip and
a flat one, flat in the wire's colour; the posts were already their models): the remaking about 8 ms, every 2
updates, 130-142 frames a second on the 144 Hz screen. WOWENGINE_WALK_WHY logs why each unit drawn as a picture is
one, and where the wires are. The battle itself still updates
every tick; the camera is still drawn between its last two updates. The scripted runs (--screenshot, --frames, --agent) keep SDL_Renderer
and read the picture back, without the frames between, so their pictures are as before; WOWENGINE_GPU_WINDOW gives
them the card's window too, and WOWENGINE_GPU_SHOTS=<folder> saves the window's first 240 frames with the view in
them as it shows them. The window is the card's only when the setting is on as the game starts.

**Glides (round 547)**: every change of view eases over 18 updates: F8 from the battle's own view (the game's
projection matched by a narrow lens from far off, at its zoom) into the view from above, V down to walking and back
up, Home back to the game's angle, and F8 or Escape back to the battle's view, which is scrolled to the point you
were looking at.

**The battle running (round 548)**: P lets the battle go on in the 3D view. Each update the units are made again
(their models posed where they've got to, a picture for what has none) and the flying effects added as pictures in
the air at their place and height, each its sprite's frame in the battle's colours; the bursts and smoke, which the
battle draws at 50%, drawn last and half over what's there (r3d Texture::half). The buildings and scenery are kept,
and made again only when one goes. While it runs the picture is drawn at its own size (not twice over) to keep up.
A click there goes to the battle's own handling: the unit under the mouse (within its size on the screen), or the
ground under it along the ray from the eye, is where the battle is told the click was, its view scrolled there as a
button's pressed; so a click selects, a drag boxes, a click on the ground orders the selected there. The selected
are marked with their corners and health bars as the battle marks them (DrawWalkMarks). The right button and the
panels aren't in the 3D view yet.

**Watching (round 548)**: C, from above, follows the fighting: the point looked at drifts to the middle of the
flying effects (else of the units) and the view slowly turns round it, the battle running. From walking, C goes up
first. Home, V or C again stop it.

**Backs (round 548, taken out in round 550)**: every face a building's picture holds was also
mirrored front to back about the building's middle (gone: on a building not the same front and back, such as the
Command Post, the mirror stood in front as a second roof and closed its sandbag corners into squares; the owner: "get
rid of the mirroring as well in general"). It was, which closes its back; 2 also drops each open edge facing away
from the game's camera to the ground as a wall (good for plain boxes, wrong under overhangs); 0 leaves them open
(core/IobMesh CloseIobMesh).

**What's missing (round 548)**: L tints the standing pictures red and the
texture pack's models green, and writes the list of what's a picture (by its IOB's name, or the unit's type) to
WoWEngine.log: the models still to make.

**Panels (round 549)**: with the battle running, the group icons and the minimap are drawn over the 3D view. A click
on a group icon works as in the battle; a click on the minimap takes the 3D camera there.

**Riding (round 549)**: R puts the view in a unit, the first of your own selected, else the one in the middle of the
view, the battle running. Up or W drives on (a move order a little ahead the way you face, given again while held),
Down or S halts, Left and Right turn, Space fires at the middle of the view (an attack order on an enemy, else fire
at the ground there), + and - look. R gets out to the view from above; Escape gets out and goes back. The eye is on
top of the unit's model and the unit isn't drawn. A Martian is ridden inside the Martian HUD (HUD-UL ... HUD-BR.SPR,
graphics 0x62-0x67 in Dat.wow, unused by the PC game), its health bar under it. The ride ends if the unit dies.
H lays the HUD's corners out nine ways: 0 each by its name; 1-4 one piece (UL, UR, BL, BR) mirrored into all four
corners; 5-8 the same turned a quarter. [Modern] "Martian HUD layout". G: the sight, the two middle pieces closing
into a ring round the middle (HUD-BM above, HUD-UM below) at their size (1, the default), doubled (2) or the small
cross (0), [Modern]
"Martian HUD sight". V: first or third person (behind and above it; Page Up / Down nearer and farther), [Modern]
"Ride view". A flying machine rides at its own height; its height isn't flown by hand (the battle's own).

**The right button (round 550)**: with the battle running in the 3D view, the right button held opens the battle's
menu where the mouse is, about the unit under it (or the selection), and its items work as in the battle. Build opens
the Build List over the 3D view; the building to place is a footprint on the 3D ground, green where it can go and red
where not (a fence or wall's line from its anchor), following the mouse; a click puts it there. Riding, the right
button's menu is about the unit ridden, and the footprint sits where the sight is (a click places it), so a
construction machine can build from inside. Only machines are ridden (not a building or a gun emplacement).

**Watching the demo battles and replays (round 551)**: `[Modern] "Watch in 3D"` (0 never, the default; 1 the demo
battles; 2 the replays; 3 both) opens those battles in the 3D view from above, the battle running and watching on
(C), the camera following the fighting by itself; Escape or F8 back to the battle's own view. A replay's speed is set
by the war map's calendar (the clock or the globe at the top right, its slider, the digits 1-9 and 0, a click elsewhere back to normal), in 3D
too, and F9 hides the HUD (`[Modern] "Hide the HUD"`), for a clean picture to film.

## What it isn't yet, and the next steps

Cut-outs are flat (seen from the side they are thin), objects whose pieces touch become one cut-out, flying things
stand where their shadow-less picture is, and the field is as it was when F8 was pressed. The steps after, each a
Modern option of its own, in order:

1. **Pictures kept fresh**: the walk with the battle running, the moving units drawn each frame as cut-outs of
   their own (their own sprite or model drawn into a small picture) over the captured ground.
2. **Riding a unit**: the camera on a selected unit, looking where it faces, as it moves under the player's orders.
3. **Driving a unit** (the "Doom-like" control): the keys steer the unit ridden, its orders made from them, so a
   record keeps them and replays them as any other orders (the record is the game's state: SKIRMISH.md "One state,
   three forms").
4. **Models seen from any side**: the vehicles' WOF models drawn at the view's own angle rather than as cut-outs,
   and the buildings rebuilt from their IOB pictures where they can be (PLAN I17's rotation options).
5. **A mod layer**: what is drawn, and how, as settings of their own (render styles, colours, sprite sets), each a
   dimension of the engine's own state space (docs/STATESPACE.md).

**3D Battleview (V034-PLAN.md 4.3, the owner: "add a '3D Battleview' tickbox in the options")**: [Modern] "3D
Battleview", a tickbox in the Display Settings menu above "Watch in 3D". On, read as the game starts: the window is
the GPU's (as "Walk about GPU") and each battle opens in the 3D view from the battle's own angle, running (P pauses
it); F8 goes to the battle's own view and back (Walk about's F8 is on with it). The fog of war is kept: the other
side's units unseen (`fogged`, as the battle's own view hides them) aren't drawn, can't be picked by a click, and
their fence wires aren't drawn. Not in a network match (Walk about's pause), nor when a demo or replay is watched in
3D ("Watch in 3D" has those).

**The ground's shade (the owner: the unseen ground darkened, the ground changed where the battle changes it)**: the
ground's picture is captured once, at the levels the battle's view drew it with then. Its look afterwards changes
only by its landscape vertices' levels (TerrainView::Render: the lit level less the scorch and the moving lights,
times the fog's dimming, through the terrain's levels table): the shells' scorch (Landscape::Scorch, the craters
too) and, in the 3D Battleview, the fog. So nothing is captured again: WalkShade works out each vertex's level now
over its level at the capture (x 128, a byte a vertex, walk.shade) at each remaking of the units, and the ground's
picture is darkened by it between the four nearest vertices (r3d::Texture::shade; the GPU's material flag 16, the map
in its own storage buffer, t4, sent whole when it changes, about 60 KB), the software and the GPU alike (a battle's
frame 0.015% of pixels apart). Walk about (not the Battleview) keeps the fog off, a look, but shows the scorch.
WOWENGINE_WALK_TIME logs how many vertices are darker. Still to come: a dragged box to select.

**The 3D view's box (V034-PLAN.md 4.3, the owner: "do the drag box")**: the left button pressed on the field in the
running 3D view is held back (WalkBoxButton): let go within 4 pixels, the press and the release go on as the click
they were (select, order, as before); moved further, the battle's own box is drawn as it's dragged (DrawDragBox, the
battle's lines and corner pieces) and, let go, the battle's own choosing (ReleaseLeft: the player's vehicles, else
with "Selection keys" the defence guns, Shift adding) takes each unit where the 3D view shows it (WalkUnitScreen: its
middle, a little up, projected by the camera as drawn) instead of where the battle's view would. Units unseen in the
fog aren't taken, as in the battle.

**The pointer (the owner: "make sure the main mouse pointer is hardware drawn")**: the game's pointer is the
system's cursor (FrontEnd::HardwareCursor): its sprite and frame drawn as DrawCursor draws them, on black and on
white (its pixels where they agree), cut to size, made the picture's scale on the screen (window pixels a picture
pixel, the smaller of the two when letterboxed; each pixel a block), the hot spot the mouse's point; kept for each
sprite, frame and scale and given to SDL_SetCursor as it changes (the animated ones frame by frame). So it moves
with the mouse at the system's own rate whatever the battle's frames. Over a movie it's hidden; [WoW Engine] "System
Cursor" gives the system's own arrow. The scripted runs (--screenshot, --frames, --agent) still draw it into the
picture, so their pictures have it.

**Shadows (the owner: "start polish")**: the units' shadows on the 3D ground are the battle's own: each unit's
shadow parts (0x14B-0x14D, made with "Show vehicle shadows", posed with it and stretched by the sun as the battle
draws them) laid flat where they lie on a shadows' map, a byte every 4 world units (two texels), at each remaking of
the units (WalkShadows: each face's cells whose middles it covers, where its own picture isn't see-through, set to
150, about 0.6 of the light; last time's lit again first). The ground's picture is darkened by it as by the shade map
(r3d::Texture::shadow, the GPU's material flag 32, the map after the shade map in the same buffer; about 1.6 MB sent
at each remaking), the software and the GPU alike (0.002% of pixels apart). Units unseen in the fog cast none in the
Battleview. *Approximations*: the battle darkens through b16.hsh by the face's level, here one darkness; shadows fall
on the ground only, and move at the remakings (every 2 updates here) while their units are drawn between them.
Noted, not changed (the owner: don't speed things up): the model units' atlases, about 47 MB, are sent to the GPU
again at each remaking, the Dynamic layer's pictures being dropped with it.

**Night and the battle's lights (the owner: "yes please", the polish's next)**: the 3D view's models are lit as the
battle lights them. The battle's lights (the lamps, the headlights and the light parts, the flashes and fires as they
fade: FaceLights, now shared with the battle's own drawing) are taken at each making of the models: the WOF models'
faces get them and their fog level (WofInstance::Faces, as the battle's Draw), the IOB models their levels with the
two nearest added (IsoLit, the battle's own 0x4113F0 code, moved out of DrawLand to be shared). The ground already
took the moving lights and the hour (the shade map, the ground's capture). The sky: by day the ambient light's blue
as before; towards night (the hour's fourth float, 1 at night) the land's shade table's colours nearest that blue
and its haze, a quarter and a third of the way up its levels, so the night's green is the sky's too, and dusk dark.
The props and the standing pictures keep the light they were captured in.

**Crossed scenery (the owner: "yes", the polish's trees and effects)**: the scenery drawn as pictures (the trees and
the red weed, anything of the land's without a mesh: WalkProps) no longer turns to face the camera: each stands twice,
upright, crossed at its point along the world's x and y (Walk::WalkCrossed, four triangles, the Static layer), a
pixel a world unit across and HeightPerRow up, so from the battle's own angle it's the picture the battle shows and
from the ground it has its height and stays where it is as the camera goes round. From straight up the map the x one
faces the camera and the y one is edge on. Close up the pictures are what they are, the battle's few pixels. The
bursts, smoke and shells stay pictures turned to the camera, the usual way with such effects. Software and GPU alike
(0.003% of pixels apart); the running battle about 128 frames a second.

**Shadows moving with their units (the owner: "make the shadows move smoothly with the units")**: the shadows' map
(a CPU map over the ground, changed at each remaking) is gone. Each shadow part's faces now lie on the ground under
their corners (Walk::ShadowFace, z the ground's height there) and are drawn as shadows (r3d::Painter::Shadow): where
the shadow's own texels aren't see-through and it's in front of what's drawn (ShadowBias 6 toward the camera, on the
ground's coarser mesh), what's there is darkened to ShadowDark / 255, once a sample however many shadows fall on it,
the depth left as it was. In software a byte a sample (Target::shadowed, cleared with the picture); on the GPU a
stencil (the depth now D32_FLOAT_S8_UINT, or D24_UNORM_S8_UINT), the ShadowPipe multiplying what's there by the
shader's darkness (material flag 64) where the stencil's 0 and raising it, in their own group after the solid things
and before the see-through. In the GPU's window each shadow face is drawn between where it was and is, as its unit's
faces are (matched in order while the unit's count is the same: all of them in the replay measured), so they move
with their units at the monitor's rate. The GPU test draws two overlapping shadows (software and GPU alike, the
overlap no darker); a battle's frame 0.006% of pixels apart; about 128 frames a second running.

**The owner's four (after playing the 3D Battleview)**:
1. *"No mouse edge scrolling"*: in the 3D view from above, the mouse at the picture's edge (the battle's edge: 32
   pixels windowed, [Screen] "Scroll Border" full screen) pans the camera, quicker further from the middle; not with a
   popup open, a box being dragged, or the mouse out of the window.
2. *"Shadows are hard edged squares"*: a shadow's texel is the row of dat\b16.hsh it darkens through (its low 6 bits,
   the battle's shadow span), not a mask, so every texel darkened alike made a square. Each shadow's picture is now its
   atlas's texels each the darkness that row gives a full green (Walk::shadowPics, made once for each atlas's bytes),
   sampled smoothly, what's under it multiplied by it (r3d::Painter::Shadow takes that picture; the GPU's flag 64
   outputs its colour): soft pools, as the battle's.
3. *"No headlights on the terrain"*: the battle adds its lights (the light parts: headlights, lamps) to the ground's
   vertices as it draws its view (TerrainView::AddLight); the 3D ground's picture is captured without them. WalkShade
   now does the same onto the vertices' shown levels (after the fog's dimming) before taking them through the levels
   table, each update while the battle runs. The shade map's scale is 32 as captured (it was 128), so the ground can
   be lit up to eight times its captured level (the night's lights).
4. *"The unit hover does not always change to show selectable unit"*: the pointer's choice (CursorAt) hit the
   battle's own view at the mouse's point, which in 3D is somewhere else. It now takes the unit the 3D view shows
   there (WalkPick), and a click on a unit is given to the battle at the unit's hotspot's middle (UnitScreen), not its
   foot, so tall units are hit as they're hovered.

**The owner's next four**:
1. *"the headlights are not as bright as the original"*: the shade table isn't a brightness: its high levels go
   towards yellow and white (a dark green texel at level 31 is 0x107908, at 61 0xB5F721), so scaling the captured colour
   by the level's ratio left the pools dim and green. The shade map is now two words a vertex, each channel a gain
   (/ 32) and an addition ((b - 128) x 2), fitted by least squares over the table's 256 colours from the level
   captured to the level now (Walk::shadeFits, 64 x 64, made as needed); the fog's dimming and scorch go the same way.
   The night sky's colours were taken at darker levels (the haze was lime).
2. *"theres a crosshair in the middle of the screen"*: from above there's no sight (the mouse is the pointer); on
   foot it stays.
3. *"The middle mouse button being held should allow for view rotation around the point currently pointed at"*:
   WalkTurnDrag: the ground under the mouse as the middle button goes down is the pivot; across, the camera and the
   point it looks at turn round it (0.35 degrees a pixel); up and down tilt. Edge scrolling waits while it turns.
4. *"some units textures flicker as they move around"*: a WOF's pieces come in the battle's depth order, which changes
   as a unit turns, and the frames between updates paired each face with the one in its place the update before: in
   the demo replay about 3% of the units' faces a frame (up to 1,800) were drawn from another face's corners. Faces
   carry their piece and number (WofInstance::Face::id, with the part) and are paired by that. Faces of one part in one
   plane (markings) are pulled half a unit towards the eye for each earlier one, so they can't fight in the depth buffer.

**More from the owner (3D Battleview)**:
- *Escape switched the view back to 2D*: in the 3D Battleview Escape is the battle's menu, as in 2D (F8 switches back).
- *The middle button* only turns the view round the point pressed on (across; up and down do nothing), and the mouse is
  put back at the window pixel the turn began at after each move, so the pointer stays in place.
- *The opening view shifts*: the 3D Battleview opens at once on the battle's own point, angle and size, with no glide
  in from the 2D view (the glide's lens change, 8 to 70 degrees, was the shift).

**From the owner's 'Fallback' battle (3D Battleview)**:
- *Slowdowns as scenery goes*: a prop destroyed took every prop's picture again; now only its own pictures and faces
  are taken out (Sprite::prop, ModelFace::prop), a full remaking only when one comes back or a new one comes.
- *Fences and objects shifting*: a unit gone shifts the units' list, and the frames between remakings paired each
  later unit with the one before's last place. Pictures, faces and shadows are keyed by their units' ids
  (Sprite::key, WalkKeys), the effects by their serials, so the effects are drawn between their places too.
- *Edge and keyboard scrolling*: the pans are in the battle's screen pixels (the edge as fast as the battle's,
  0x484DF0); a key held is moved by smoothly each update, its press and the system's repeats no longer jumping too.
- *Anisotropic filtering*: [Modern] "3D anisotropic filtering" (0 off, 2-16), in the options menu after "3D
  Battleview": the shader's samples spread along each pixel's footprint (Walk3D.hlsl Taps). The 2 x 2 supersampling
  is the antialiasing, always on.
- *The effects*: [Modern] "3D effects" (0 off, the default; 1 over the original's pictures; 2 in their place), in the
  options menu after the lens, taken at once. Each weapon has its own look (WalkFx.cpp WeaponLook): heat, UV and
  X-rays, lightning, glue, mind weapons, freeze, tracers and flak, muzzle flashes, shell and canister trails; the
  explosions glow, spark, ring and light the ground round them, and hot air ripples. shaders/Fx3D.hlsl draws them
  over the GPU's scene, so the option draws the 3D view on the graphics card; with no card there are none. A look
  only: the battle is the same with it on or off.
- *Smoothing (the owner: "tesselate the objects and units slightly with angles of 35.3 or under")*: [Modern] "3D
  smoothing" (0 off, the default; 1 slight, each model triangle in 4; 2 more, in 9), in the options menu after the
  effects, taken at once. core/Smooth3D: PN triangles. An edge whose faces bend by the angle or less is rounded;
  sharper edges stay, though an outline (a rim, a wheel) that turns that much or less at each corner rounds too. The
  angle is [Modern] "3D smoothing angle" (the owner: "chosen from a range"), 35.3 (the default) to 89.9, the slider
  under the smoothing's: right angles stay sharp at any.
  Faces lying over one another (markings) stay flat, and no corner moves. Units and building meshes alike
  (BattleMap::WalkSmooth); the pictures (trees), the ground and the shadows are as before. A look only. It draws up
  to 4 or 9 times the model triangles (sector 12's skirmish: 15,000 faces off, 115,000 at "more").
- *The lens from above*: [Modern] "3D lens" (default 8, 2-90 degrees), in the options menu after the filtering, taken
  at once. 8 is the battle's own view's (OriginalPose), so F8 goes between the two with nothing moving and the view
  from above has the 2D's flat look; the old look was 70. CurrentPose keeps the size at the middle (its scale) at any
  lens, so only the camera's distance changes (PoseCamera: focal / scale), and picking, the wheel and the panning
  follow without change. On foot stays at 70.
- *Units and buildings at an angle*: WofInstance::Transform turns each model by the 2D camera (-110 of 4096 about x);
  WofInstance::LevelMap gives the move to the same pose without it, applied to the unit's faces, parts, shadows and
  guns' points (WalkUpright). Building meshes fitted to pictures: the pictures are no rigid model under the game's view
  (often half as tall as their width makes them), so a rigid fit leant them; the 3D view takes the level mesh
  (IobMesh::level, the corners' lx/ly/lz): the model's height straight up, its plan what the picture needs, the
  picture the same. Else the fit stood upright where it leans 30 degrees or less. (The OBJ export keeps the fit.)
- *The middle button's tilt not radial*: OrbitTilt swings the camera on a circle round the point pressed on (the
  keys' tilt round the point looked at), its distance kept; the tilt alone had raised the camera straight up.
- *Weapon effects invisible*: the guns' beams (heat rays, lasers, the firing streams) and the shells' glow, which the
  battle draws with its view (BuildBeams), are drawn in 3D (WalkBeams): two crossed strips a quad, the atlas's cells
  as the battle picks them.
- *Bridges missing, vehicles not crossing*: the bridges' segments are models of no unit and no prop, which the 3D
  view never drew (WalkModels(-1) now does, with the units). The crossing itself worked: with nothing drawn, the
  river was clicked. A click on a bridge in 3D is on its deck (WalkPick), and over its span is its end nearer the
  click (WalkMouse: the battle sends a move to the nearest vertex a group can stand on, from mid-river a bank).
- *Bridges drawn over the units beside them* (the owner: "bridge objects seem to overlap the larger units"): a
  segment was an object, drawn over another by the battle's order, so one with the nearer key covered a big unit
  standing just behind it. A bridge's faces are now drawn with the ground, by depth alone (ModelFace::deck), pushed
  back 4 units (DeckSink) so what stands on the deck isn't lost in it.
- *Gun turrets wobbling on a moving unit* (the owner): a turret is a model of its own, posed at a whole world point
  (the hull's rounded point, or its offset cut to whole units), and only the unit's fraction was added to it. The 3D
  view now moves each part to where the unrounded hull holds it (WalkPartShift), its shadow too.
- *Buildings too badly fitted*: a model whose fit is too far from its picture (IobMesh::ok false: some London
  terraces, the Houses of Parliament and its tower, the Abbey, the timber yard) was its picture standing flat; it is a
  box now (BoxIobMesh): its front's foot at the picture's bottom, its plan centred on its ground point (within about
  15% of the good fits' depth and 5% of their height), the picture laid on its roof and front as the game's view sees
  them, its back and sides the front's walls again, the see-through pixels cut out. The trees and hedges (no faces to
  fit) stay pictures. A model whose y moves its picture across by more than 15% of its scale (the terraces turned 90
  degrees, LH*_90F: Glasgow's "very angled" hooks behind the terraces) keeps its height on another axis, so it is a
  box too. WOWENGINE_WALK_BOXES=1 makes every fitted building a box, to compare; a name (WOWENGINE_WALK_BOXES=LH22)
  those whose file has it.
- *The previous battle's map in 3D*: the GPU painter is one for the whole game and keeps a layer while its key
  stands; the layers' generations counted from 1 in each battle, so a new battle's first key was the last one's and
  its ground was kept (the units over the old map's water). Every generation is new across battles (NextGpuGen).
- *A key between the overhead 3D view and 2D*: with "3D Battleview", F8 goes between the battle's 2D view and the 3D
  view from above (the battle running in it, as it opened); Shift+F8 walks it in first person. Without it, as before.
- *Buildings floating on slopes*: a building stood at the ground's height under its screen point; its foot (the corners
  at its lowest) now reaches down to the ground under each corner where that's lower (WalkIob).
- *The factories off their chimneys' middle*: the level mesh's up is the model's y, a little tipped toward its depth in
  most models (the rigid fits' lean about x), which put the plan behind the object's point (the cotton mill 35 units
  north of its four chimneys, whose middle is its point). The picture can't tell up from depth along the view, so up
  is turned about the model's across to the turn (within 25 degrees) that centres the plan on its point (IobMesh::
  levelTurn): upright, the picture the same. Not for the parts of a unit's building (the bases, the power plant), whose
  point is the whole one's, nor a picture not round its point across.
- *The camera's limits*: in the 3D Battleview the view from above tilts 35 to 89 degrees down (89: straight down but
  for a sliver) and turns at most 45 degrees either side of north (OrbitTiltLo/Hi, OrbitTurnClamp); the eye 86 to 3430
  from the point looked at whatever the tilt (the zoom and the pan by it). Elsewhere (Watch in 3D) as before.
- *The middle button's pivot*: let go as soon as the button is up (WalkUpdate; it was a move with it up, so a press
  again before a move kept the last pivot), and a tilt or turn the limits would have moved afterwards (the eye too
  near or far, the point looked at off the map, past the turn's limit) isn't taken, so the pivot stays put.
- *Pictures cut through (the chimneys "rusted away")*: a standing picture is the thing drawn alone less the ground's
  own picture (and its shadow: a darker copy of it); a pixel of the thing that happened to be the ground's colour, or
  darker like it, was cut out. One left out with the thing's pixels within 4 on both sides (across, or up and down)
  is put back as drawn (WalkKeep): the holes filled, the shadow beside it still left out.
- *Half of the Houses of Parliament missing, factories cut up*: a unit's building with a part that has no faces to
  fit is drawn as one picture, and that was taken in the usual 320 x 384 box, smaller than the biggest buildings. The
  box now grows to hold all of the unit's models' pictures. Such a building is drawn as its picture too when a part
  would be a box (a terrace's stand-in, which stretches a building's part out of shape).
- For checks: WOWENGINE_ORBIT="x,y,dist,tilt,angle" places the view from above; WOWENGINE_WALK_COMPARE=soft shows the
  software's picture; WOWENGINE_WALK_WHY logs the building meshes' lean and the beams drawn.
- *Buildings not where the battle's view has them (the owner: "the buildings don't align the same between the 2d and
  3d map view")*: a building's mesh stood from the ground point found back from its screen point by ScreenYToWorldY,
  which gives a landscape row's line half a cell behind the row it finds, so every building stood 0.5 to 1.5 cells
  (14 to 52 world units, 10 to 37 pixels up the screen) north of its picture; those near the low end looked right.
  Now it stands on the world point the battle put it at (a prop's, a unit's part's: WalkIobFoot), the screen point's
  ground found to the unit for anything else. Measured on sector 30's 954 buildings: off by 22.5 pixels on average
  before, 0.4 after (rounding); every box's outline within a pixel of its picture. What's left is the fits' own: a
  few pixels at the top where a chimney isn't in the mesh.
- *The terraces facing 0 degrees (the owner: "Fix the terraces")*: LH17, LH19 and LH2_00F passed the fit (rms about
  3) but, levelled after a turn of some 23 degrees, stood with their lowest corner 12 above the ground: a picture's
  pixel is a line of points the battle's view can't tell apart, and the fit took one up that line. Exact in the
  battle's projection, but WalkIob took the lowest corners straight down to the ground, putting their foot 9 pixels
  below the picture's. Now every fit slides down that line (back as much as down, kH / kY = 0.98) till its lowest
  corner is on the ground (WalkIobMesh, "grounded" in the log): its picture unchanged, the terraces' corners within
  2 pixels and their foot within 1.2; 17 other fits that stood 1 to 5 above the ground are on it too. And a fit
  whose corners, seen the battle's way, land past 6 pixels from their own pixels becomes a box (none on sector 30
  after the grounding; WOWENGINE_WALK_WHY logs each fit's worst).
- *Bases on hillsides (the owner: "Fix hillside bases")*: a mesh's foot corners hanging over ground that falls away
  were taken straight down to it (round 547's "floating off the ground at an angle"), which put the foot below the
  picture's: 10 to 28 pixels on the skirmish's hillside bases (He_Mpodz, He_pod*, F_arm2, F_Pod, F_Main). Now each
  hanging corner goes down the battle's line of sight (back kH / kY as much as down) till it meets the 3D view's
  ground (WalkIobPlace): the same pixel in the battle's view, the wall's foot tucked under to the ground; straight
  down only where the ground falls away as fast as that line (no meeting within 4 times the drop and 16 more).
  WalkIob draws from WalkIobPlace's points, so the drawing and the check agree. Skirmish seed 4F2A-91C3-0000-2's 220
  buildings: worst corner 33 pixels before, 2.4 after; sector 30's 954: 0.9 (was 2.7).
- *Pods sunk into the hill (the owner: "Look into pods")*: a unit's building's parts stand on the unit's ground
  (flat under all of them), and where the hill rises under a part the 3D view's ground covered it: on the
  skirmish's hillside Martian bases the guns and pods were 30 to 40 under it (up to all of a pod's corners), only
  their tops showing, pale and cut off; the battle's view draws its pictures over the ground, so there they're whole.
  Now a mesh whose foot is under the ground goes up the battle's line of sight (forward kH / kY as much as up: the
  same pixels) till no foot corner is more than half a unit under it, and the foot's corners left hanging come down
  to it as above (WalkIobPlace; not a prop lowered on purpose in the map edit panel). The deepest corner under the
  ground on that map: 40 before, 8 after (a few corners of 5 buildings meeting a rising slope behind them).
  "Walk align" logs each building's deepest corner under the ground and the share of its corners under it.
- WOWENGINE_WALK_ALIGN=1: over the battle's own view (F8 from the 3D one), each building's 3D mesh as wires in the
  battle's flat projection (green within 2 pixels of its picture on average, yellow within 6, red past; magenta from
  the object's point to its mesh's foot), and a "Walk align" line a building in the log as the 3D view is made: its
  corners' miss, the foot's, the mesh's outline less the picture's, and what the mesh was made from.
  It also checks the buildings' order ("Walk order", cyan on the overlay): the pixels where one building's mesh is
  nearer the camera than another's that the battle draws over it (by their meshes' depths alone).
- *The nearer drawn over the further (the owner: "buildings behind are sometime appearing over the ones that are
  closer ... the ones further from the camera should be drawn before the ones closer ... same with units")*: the
  battle draws its objects one after another by their key (RekeyViews: the object's y and its depth), the nearer
  later, so a nearer one is always over a further one. The 3D view went by its depth buffer alone, and a mesh made
  from a picture has a depth the picture never showed: on sector 30, 259 pairs of buildings (31,314 pixels) had the
  back of one over the front of the one before it, mostly where the terraces meet. Now between two objects
  (buildings, their parts, units, trees, effects, the fences' wires) the 3D view goes by their keys as the battle
  does, the key turned with the camera (r3d::Order: the key's point along the level way to the camera, the battle's
  own key at its own angle); by depth only within one object (its own faces) and against the ground, so a hill
  still hides what's behind it. The software (Raster3D: the ground's depth kept apart from the objects' order
  values) and the GPU (two passes: the ground and the shadows, keeping the ground's depth in a second target; then
  the objects, Walk3D.hlsl's OBJECTS, their order values the depth, over the ground's) draw it alike. The shadows
  fall on the ground before the objects are drawn, as the battle's are under them. WOWENGINE_WALK_SOFTWARE=1 draws
  in software however the GPU's set, to compare the two. (The shaders are rebuilt with tools/build_shaders.py and
  Microsoft's DirectX Shader Compiler, --dxc its dxc.exe.)
- *The boxes' bright top storey (the owner: "why do some of the buildings have strange brighter top parts of them?
  It seem like about 2 3rds up on about 80% of them?")*: a box (BoxIobMesh, for a picture no fit stands for: 374
  of sector 30's 954 buildings, most of its terraces) cuts across the picture's patches. Its roof is a guess at
  where the picture's roof ends, and its faces were lit from their slope to the sun, so the top storey under the
  guessed roof took the roof's bright light and the walls below came out darker: 8 levels from the battle's on
  average, the top quarter to half of each brighter, a hard line where the guessed roof meets the front. Now a
  box's faces take its picture as the battle draws it (WalkLitPicture: IsoObject::Draw at the object's lights,
  dithered as the battle's), so each pixel has its own patch's light, the same as in the battle's view (0.0 levels
  from it; the fitted meshes, lit by their own patches, 0.3). WOWENGINE_WALK_LIGHTS=1 logs, a model, how far each
  picture pixel's 3D light is from the battle's.
- *The middle button's turn and tilt and the camera's height (the owner: "can you prevent middle mouse tilting and
  rotating from doing random crazy things with the camera height")*: the view from above stood the camera over the
  ground under the point it looks at. The middle button's turn swings that point round the pivot across the hills,
  and its tilt puts it where the view meets the pivot's height, so the next frame took the ground under it
  instead: the view jumped by the difference (45 units on the skirmish's hills). And the tilt swung a 70 degree
  camera round the pivot while the 3D Battleview draws through its narrow lens from much farther back, so the pivot
  slid up to 41 pixels on the screen. Now the point looked at keeps the height the turn or tilt leaves it at
  (walk.fzOff over the ground, OrbitZ; panning or watching eases it back to the ground a tenth a step, the minimap
  and Home put it there), and the tilt swings the camera as drawn (OrbitTilt, the lens's k). Measured
  (WOWENGINE_ORBIT_DRAG="px,py,dx,dy,steps": the drag's sums run that many steps at the view's start, the camera
  and the pivot's place on the screen logged): the pivot doesn't move on the screen (0.0 pixels, turning, tilting
  or both), the camera's height changes only as smoothly as the tilt.
- *The middle button's turn optional (the owner: "can the middle mouse rotation be optional with a menu item toggle
  after the 3d settings")*: [Modern] "3D middle mouse rotation" (1, the default: as before; 0: the middle button
  does nothing in the 3D view from above, the keys still turn and tilt it), a tickbox in Display Settings after
  "3D lens from above", taken at once by a battle open behind the menu (BattleMap::SetMiddleTurn3D).

**The 3D options' own menu (the owner: "its getting too cluttered in the main graphics settings")**: Display Settings
has one "3D view" button (FrontEnd::View3DMenu, command 0x90C9). On it: 3D Battleview, anisotropic filtering, lens,
effects, smoothing, middle mouse rotation, Watch in 3D and Ride cameras. Where the notes above say Display Settings
or the options menu for one of these, it is on this menu now.
