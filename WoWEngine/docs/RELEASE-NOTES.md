# WoW Engine v0.3.5.3D

WoW Engine rebuilds Jeff Wayne's 'The War Of The Worlds' (1998) for Windows, macOS and Linux, played from the
original game's discs or disc images. Everything new is an option: a fresh install plays as the original game; one
button in Game Options turns WoW Engine's options on, and Game Options, Presets has Every modern option on and the
Modern game preset for the rest.

## Getting started

1. Extract the zip for your system anywhere you like.
2. Start **WoWInstaller** (WoWInstaller.cmd on Windows, .command on macOS, .sh on Linux) and give it the discs, or
   their .iso or .bin/.cue images (the music needs the discs or .bin/.cue). The music is ripped straight to lossless
   FLAC and the game's Dat.wow packed tighter, every file checked before it's kept: about 160 MB smaller than before.
3. From then on, **WoWLauncher** starts the game as either side. Its Options page has the patch notes, the manual,
   every guide, the language, Install again or repair and, on Windows, the original game itself.

Updating from v0.3.5 or an older WoWRevived: extract this release over it and start WoWLauncher; it brings the install
up to date by itself. Its Options page then offers **Tidy or shrink the install** to make an existing install smaller
too (the music to FLAC, Dat.wow packed); the row goes away once there's nothing left to do.

## What's new since v0.3.5

- **Procedural battle maps** (now the default on made earths): whole battle maps made from the seed, with hills,
  rivers, coasts, towns, roads, railways and landmarks that follow the war map and carry on from one sector to the
  next. Alt and the mouse wheel give a sector another map.
- **Losing the capital ends the game** is now an option (on, as the original).
- **More fixes**: a won attack is reported as won; a defence under construction shows only its base; closing the
  window saves your campaign, and a save that can't be written says so.
- **The 3D view on the graphics card**: a new renderer, with its own options. The 3D view also matches the battle's
  own view better.
- **Map edit panel**: in the battle map editor, **Y** opens one panel to select, move, turn, replace, add and delete
  objects, shape the height of the ground and paint it, in the battle's view or the 3D view.
- **3D smoothing** (off by default): rounds off the corners of units and objects, up to an angle you choose.
- **Sharper pictures** (all off by default): ScaleFX upscaling of whatever is drawn bigger than standard, and
  dedithering at two strengths.
- **Bigger screens**: 1920 x 1200, 2560 x 1440, 2560 x 1600 and 3840 x 2160, when the display is that large.
- **A Unit Speech volume** slider on Sound Control.
- **More computer turrets** (off by default).
- **Fixes**: bridges no longer cover the units beside them in the 3D view; gun turrets no longer wobble on a moving
  unit; an animated mouse pointer no longer leaves a second pointer on screen.

The full list, update by update, is PATCHNOTES.md beside the programs (and the launcher's Options, Patch notes).

## Good to know

- The civil wars are still a work in progress: their starting layouts are a first draft.
- New research pages (Pods from Mars, the carriers' research) show an "IMAGE NOT FOUND" picture until art is made for
  them.
- The original game (on Windows, the launcher's Options, Play with) plays the FLAC music with this release's
  _inmm.dll, which the launcher puts in place before each start.
- WoWRevived's HD movies are a separate download (https://github.com/Thor110/WoWRevived/releases/tag/loose, one
  zip for each release, about 600 MB): the launcher fetches them (Options, Install again or repair,
  Download the HD movies), or extract the zip for your language into the game's folder (each
  .mp4 beside its .smk) and they play (on Linux and macOS with ffmpeg installed); without them the original movies
  play.
- Found a problem? Send WoWEngine.log and WoWEngine.previous.log from the game's folder with a line on what
  happened (the WoWRevived Discord or a GitHub issue): they say what's needed to find it. This release is meant to
  bring in your reports, so every one helps.
- Everything about WoW Engine, with pictures, is in the WoWRevived README on GitHub (the WoW Engine section); the
  guides the release carries are in the launcher's Options, Guides and help.
