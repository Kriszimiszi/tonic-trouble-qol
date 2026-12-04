# Giving Ed a new model: file-side research

Status: desk research only (web sources, December 2026). Nothing here was tested against the game. Each point is marked **Fact** when a source states it, or **Inference** when it is our reading of the sources.

## Engine and tools
- **Fact:** Tonic Trouble runs on Ubisoft's OpenSpace engine, the same engine family as Rayman 2. Sources: [raymanpc wiki: OpenSpace](https://www.raymanpc.com/wiki/en/OpenSpace) (seen in search snippets only; the page refuses automated fetches) and the [Raymap README](https://github.com/byvar/raymap).
- **Fact:** Raymap is an open-source "map viewer/editor for OpenSpace games". It lists both "Tonic Trouble (PC)" and "Tonic Trouble: Special Edition (PC)". It is a Unity project (Unity 2020.3.19f1), and a web build is hosted at raym.app. The README says nothing about exporting models, saving changes back to the level files or importing meshes.
- **Fact:** A community rip of Ed's PC model exists as a [Steam Workshop item](https://steamcommunity.com/sharedfiles/filedetails/?id=3024827622). Its author says the earlier N64 rip was "incredibly broken". So Ed's mesh can be pulled out of the PC data with some tool, but the page does not say which.
- **Fact:** [RayTools](https://github.com/raytools/) publishes OpenSpaceToolbox (a level switcher and toolbox) and Ray2Mod, a modding API for Rayman 2. Nothing found says either one supports Tonic Trouble or swaps meshes.

## Option (a): new textures
- **Fact:** Texture replacement for Tonic Trouble retail is a working, documented route. Community HD and upscaled texture packs replace `Textures.cnt` in the game's data folder, and the Rayman Control Panel (RCP) has a CNT Explorer and texture sync for "Tonic Trouble (PC)". Sources: [raymanpc thread: TT texture pack](https://raymanpc.com/forum/viewtopic.php?p=1443912), [RCP on GitHub](https://www.Github.com/RayCarrot/RayCarrot.RCP.Metro).
- **Fact:** Older posts say RCP could read but not write the Montreal-era `.gf` texture format. A later post says the import worked only after converting with GF tools: 8888 for images with transparency, 888 for images without. Source: [raymanpc thread](https://raymanpc.com/forum/viewtopic.php?p=1443757).
- **Fact:** These packs overwrite `Textures.cnt`, so back it up first. One post says dgVoodoo v2.79 caused visual glitches with them; v2.78.2 or older was fine.
- **Inference:** Re-skinning Ed means finding his textures in `Textures.cnt` and replacing them at the same size and channel layout. The mesh and UVs stay unchanged. This is the lowest-risk option, and an original skin can be shared as a texture mod without shipping any game files.

## Option (b): another in-game character's mesh on Ed
- **Fact:** No source describes a model swap between characters for Tonic Trouble or Rayman 2. A 2020 raymanpc reply about swapping models in Rayman 2 said there was "no process for changing models in any version of Rayman 2". Source: [raymanpc thread](https://raymanpc.com/forum/viewtopic.php?p=1425138).
- **Inference:** No file-side tool for this seems to exist. The realistic route is at runtime: point Ed's in-memory object at a mesh that is already loaded in the level (task 2 of this run). Animation compatibility is the main unknown. Ed's skeleton and channels probably don't match another character's.

## Option (c): a custom original model
- **Fact:** The RayTwol (Rayman 2 level editor) developer wrote that "importing new models seems to be virtually impossible" because of the engine's geometry structure. A later comment adds that models aren't stored in dedicated model files, and that changing vertex or face counts is the problem. Source: [RayTwol thread](https://raymanpc.com/forum/threads/raytwol-rayman-2-level-editor-1-0-release.25013/page-5), about 2016, possibly out of date.
- **Fact:** A fan project exports Rayman 3 characters to Blender, but needs "manual labour for each model separately". Source: [raymanpc thread](https://www.raymanpc.com/forum/viewtopic.php?p=1438688).
- **Inference:** Exporting a model out of the game is possible, but no known tool imports one back in. A custom model would need either a new level-file writer (large, and the level files are part of the game) or building the geometry in memory at runtime and attaching it to Ed. Both are research projects, not configuration. A middle ground is to keep Ed's vertex and face counts and only move his vertices: a reshape, not a new topology.

## OpenTonic (the best source found so far)
[OpenTonic](https://github.com/seco560/OpenTonic) is an open-source reimplementation of Tonic Trouble (C core plus Swift and SDL3 frontends, October to November 2026). Its converter reads the original retail data, and its notes document the level and character structures in detail. It was tested with the **European** retail release; this mod targets the English retail exe, so every offset below must be checked in live memory (task 2). The repo has **no licence**: we can read its notes for facts and credit them, but we can't copy its code. Sources: its `README.md`, `docs/NOTES.md` ("Level structure"), `docs/TYPES.md` and `docs/ENGINE.md` ("CUSTOMIZATION").

- **Fact (per OpenTonic):** the character chain is Perso → Perso3dData (+0) → **object list** (+0xC; falls back to +0x10, then to the family's default list at family +0x1C) and family (+0x14). Each object-list entry is {scale pointer, PhysicalObject}.
- **Fact (per OpenTonic):** the animation picks which object-list entry each **channel** draws, frame by frame. A channel is a bone-like slot with its own position, rotation and scale per keyframe.
- **Fact (per OpenTonic):** Super Ed is drawn by this mechanism. His parts are extra entries in Ed's own object list, and the Super Ed states show objects 28, 80 and so on instead of 0, 37, 97. So the game already swaps Ed's look by changing which list entries the channels draw.
- **Fact (per OpenTonic):** the drawable chain is PhysicalObject (3 pointers in TT) → VisualSet (one LOD) → GeometricObject → elements (type 1 = indexed triangles) → GameMaterial → VisualMaterial → TextureInfo (its name at +0x54 is the path inside `Textures.cnt`).
- **Fact (per OpenTonic):** `.gf` textures come in 565, 1555, 4444 and 88 pixel formats with planar RLE, and rows are stored bottom-up. The level files (`.sna`/`.rtb`) use a rolling 10-byte XOR key.
- **Fact (per OpenTonic):** OpenTonic has an Ed **skin** system: six re-skins (VISOR, DAPPER, FENCER, MECHANIC, AVIATOR, NINJA) generated by code from Ed's own textures, with a texture-path override per skin. This only runs inside OpenTonic, not in the original game.
- **Fact (per OpenTonic):** OpenTonic can import glTF models, so far as levels and a drivable car.

What this changes:
- **(a) Textures:** the skin system shows that Ed's look comes down to a known, small set of texture files. Re-skinning him in the original game means replacing those files in `Textures.cnt`.
- **(b) Another character's mesh:** there is a concrete runtime route. Point entries in Ed's object list at another character's PhysicalObjects that are already loaded. Ed's animation keeps driving the channels, so no skeleton remap is needed for it to move. Parts will sit where Ed's parts sit, so they may look wrong. Super Ed is the game's own proof that the list can change.
- **(c) A custom model:** the route is the same, but with our own GeometricObject (vertices, triangles, material, texture) built in the mod's memory and attached to a PhysicalObject. Nothing is written to the game files. This is still the hardest option, but it is now a defined engineering task, no longer an open question. A separate path is a custom Ed inside OpenTonic itself, which already imports glTF. That would be a different project from this mod.

## Open questions for later tasks
- Which tool made the PC rip of Ed, and does it read the retail files this mod targets?
- Where does Ed's geometry hang off his superobject at runtime (task 2)? Start from OpenTonic's chain: SuperObject data → Perso → Perso3dData (+0) → object list (+0xC). Check every offset against the English exe.
- How many entries does Ed's object list have, and are other characters' PhysicalObjects in the same level safe to share (lifetime, sector, lighting)?
- Do Raymap's wiki or issues mention write-back? They weren't read; the [Wiki folder](https://github.com/byvar/raymap/tree/master/Wiki) is the next place to look.

## Source gaps
The raymanpc wiki and forum pages refused automated fetches (HTTP 403). Claims from them come from search-result snippets. The verifier (task 4) should check them in a browser.
