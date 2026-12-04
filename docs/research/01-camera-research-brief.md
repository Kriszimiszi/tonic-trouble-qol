# Task 1: Camera research brief

Written 2026-12-03. Target: English retail `TonicTrouble.exe` (SHA256 `37631F2F…`), image base `0x400000`, running with Tonic Trouble Fix 1.0.0.

Each section separates **Facts** (read from source code, files or documentation) from **Guesses** (my inferences, to be checked in task 2).

---

## 1. How the camera works in the engine

**Facts**
- Tonic Trouble runs on Ubisoft's OpenSpace engine (originally called CPA), the same engine as Rayman 2. ([RaymanPC wiki](https://www.raymanpc.com/wiki/en/OpenSpace), [Raymap](https://github.com/byvar/raymap))
- The game's camera tuning is a plain-text file, `GAMEDATA\Camera.cst`. It shows the camera:
  - uses a collision sphere (radius 0.35) and ray casts to decide whether it can move to a point or see a point;
  - computes an "ideal position" around its target (base angle π/4, falling back to π/8 when blocked);
  - eases toward that position (linear speed 3.0, angular speed 2.8), and forces a move if it has been stuck for 60 ticks.
- In Rayman 2 (a later build of the same engine), camera movement goes through three engine functions: a "camera mechanics" dynamics routine, plus "force camera position" and "force camera target". Two Rayman 2 mods take over the camera by patching each of those three functions to return immediately, then writing the camera's matrix themselves every frame:
  - [Rayman2FunBox](https://github.com/rtsonneveld/Rayman2FunBox), first-person mode (`FpsMode.cs`);
  - [Rayman 2 Cinematic Mod](https://github.com/CocoHfl/Rayman2CinematicMod).
  Their addresses are for Rayman 2's executable and do **not** apply to Tonic Trouble.
- Rayman 2's camera is a game object with its own AI. The mods find it through a camera array pointer, then follow pointers to its matrix, its target (Rayman) and its field of view.
- Tonic Trouble Fix hooks a function in our exe at `0x442210` that takes a pointer to camera data and sets the field of view at float index `0x19` (byte offset `0x64`). That is a confirmed entry point to the camera structure in **our** exe.
- The game creates a DirectInput mouse device (set up around `0x478B8D`). Tonic Trouble Fix captures that device so it can release and re-acquire the mouse in windowed mode.

**Guesses**
- Tonic Trouble probably has the same three camera functions as Rayman 2. Matching code shapes between the two executables should locate them.
- For a mouse-controlled camera that still **follows Ed**, we should not switch off the camera mechanics the way the Rayman 2 mods do, because that loses collision handling and scripted shots. A better approach is to add a mouse-driven turn/tilt offset to the "ideal position" before the game's collision checks run, so walls still push the camera in.
- Scripted camera zones ("cine info" and "private target" in `Camera.cst`) probably override the ideal position. The mod should step aside while one is active.

## 2. Existing mods and tools to learn from

| Project | What it shows | License |
|---|---|---|
| [Rayman2FunBox](https://github.com/rtsonneveld/Rayman2FunBox) (`FpsMode.cs`) | Mouse/keyboard first-person camera: disables the three camera functions, reads the target's matrix (including parent objects), writes the camera matrix each frame, special-cases some actors | none stated |
| [Rayman 2 Cinematic Mod](https://github.com/CocoHfl/Rayman2CinematicMod) | Keyboard free camera (move, turn, tilt, roll). Hooks the engine's per-frame function to run code once per frame, and hooks keyboard input | none stated |
| [Raymap](https://github.com/byvar/raymap) | Map viewer that reads Tonic Trouble's data (retail PC and Special Edition): game objects, AI variables, input action tables. Useful for spotting the camera object and its variables | none stated |
| [Ray2Fix](https://github.com/spitfirex86/Ray2Fix) | Rayman 2's equivalent of Tonic Trouble Fix; also used as a basic mod loader | see repo |

I found **no existing Tonic Trouble mouse-camera mod**.

## 3. How Tonic Trouble Fix hooks the game, and its license

**Facts** (from [the source](https://github.com/RibShark/TonicTroubleFix), `src/module/`)
- **License:** GPL-3.0-or-later. You may modify it and build on it. If a modified version is ever shared, its source must be shared under the GPL too. Personal use has no extra obligations.
- **Loading:** it's built as `msacm32.dll`, which the game imports. Windows loads it from the game folder first, and it passes every real msacm32 call on to `C:\Windows\System32\msacm32.dll`.
- **Timing:** the file on disk is encrypted by copy protection, so the game's code only exists in memory after it unpacks itself. The fix waits for that by hooking `CreateMutexA` (the `HookInit` helper from CookiePLMonster's [ModUtils](https://github.com/CookiePLMonster/ModUtils)), then applies all its patches.
- **Tools:** [safetyhook](https://github.com/cursey/safetyhook) for inline and mid-function hooks, and byte-pattern scanning to find code.
- **Addresses noted in its source (for our exe):**
  - `0x45D0A0`: copy-protection routine. It raises an exception at startup (`0x45D0A6`), which the fix catches.
  - `0x442210`: camera field-of-view function (camera data pointer as the 3rd argument).
  - `0x478B8D` / `0x478E62`: DirectInput mouse setup and automatic mouse re-acquire.
  - `0x401CEF`: window procedure setup.
  - `0x43E910`: graphics library setup.
  - `0x411F60`: frame timing mode.
- **Other files it ships:** `dxwrapper.dll` (DirectDraw to Direct3D 9), `dinput.dll` (Xidi, gamepad support through DirectInput), `dinput8.dll` (SDL3 input).

**What this means for the mod**
- **Option A, fork Tonic Trouble Fix:** add the mouse camera to its `msacm32.dll`. This reuses its proven loading and hook setup, and the GPL allows it. Removing the mod means putting back the original `msacm32.dll`.
- **Option B, separate DLL:** this matches the current plan. It needs its own way to load without taking a file name the fix already uses (`msacm32`, `dinput`, `dinput8`, `dxwrapper`). `winmm.dll` is a candidate because the game imports it and the fix doesn't use it. The DLL must also wait until the game has unpacked itself.
- Decision for you before task 3. Now that the license is known to allow it, A is simpler; B keeps the mod removable as one file.

## 4. Built-in camera controls

**Facts**
- On a controller you can remap Jump, Side Step, Action, Shoot, **Look** and **Camera Angle**, and 10 keyboard keys can be remapped. F4 opens a debug console. ([PCGamingWiki](https://www.pcgamingwiki.com/wiki/Tonic_Trouble))
- Tonic Trouble Fix hides the "control type" menu item and forces joystick input on.

**Open**
- The manual's text couldn't be extracted (its pages may be images). So it's unconfirmed what **Look** does (first-person view?) and what **Camera Angle** does (cycle fixed angles, or turn the camera?). A quick look at the in-game Controls menu would answer it.

## Open questions for task 2 (camera memory map)

1. Where is Tonic Trouble's equivalent of Rayman 2's camera array pointer, and where are the camera object's matrix, target and ideal position?
2. Do the three camera functions exist in our exe, and at which addresses?
3. If we write a turn offset each frame, does it survive the camera AI, or must we hook just after the ideal position is computed?
4. Does the game use the DirectInput mouse during gameplay already, or only in menus?
5. How do scripted camera zones take over, and how can the mod detect that one is active?

## Proposed method for task 2

1. **Get readable code:** while the game runs (you launch it), save a copy of `TonicTrouble.exe` from memory. The file on disk is encrypted. This needs either a small read-only memory dump script I write, or x32dbg with the Scylla plugin (a download, so I'll ask first).
2. **Static analysis:** load that copy in Ghidra (a download, so I'll ask first). Start from `0x442210` (camera data) and the fix's other known addresses, and look for code matching Rayman 2's three camera functions.
3. **Live check:** read the camera's values while you press Camera Angle and move Ed, to confirm which numbers are the angle, tilt and distance.

## Sources
- RibShark, Tonic Trouble Fix: <https://github.com/RibShark/TonicTroubleFix>
- PCGamingWiki, Tonic Trouble: <https://www.pcgamingwiki.com/wiki/Tonic_Trouble>
- rtsonneveld, Rayman2FunBox: <https://github.com/rtsonneveld/Rayman2FunBox>
- CocoHfl, Rayman 2 Cinematic Mod: <https://github.com/CocoHfl/Rayman2CinematicMod>
- byvar, Raymap: <https://github.com/byvar/raymap>
- RaymanPC wiki, OpenSpace: <https://www.raymanpc.com/wiki/en/OpenSpace>
- Ray2Fix: <https://github.com/spitfirex86/Ray2Fix>
- The game's own `GAMEDATA\Camera.cst` (read locally, not included)
