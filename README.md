# Tonic Trouble QoL

Quality-of-life mod for the 1999 PC game **Tonic Trouble**, built from modules. The first module is a modern mouse camera; more (movement, GUI) are planned.

Supported: the English retail PC version (`TonicTrouble.exe` SHA256 `37631F2F…`, image base `0x400000`) running with [Tonic Trouble Fix](https://github.com/RibShark/TonicTroubleFix) 1.0.0. The mod contains only original code and no game files; you need your own copy of the game.

## Modules

### Camera (`[Camera]`)
- **Mouse look:** moving the mouse turns the camera around Ed and tilts it up and down, at once and without smoothing.
- **Direct camera:** the mod builds the view itself, like a modern third-person game. The camera follows Ed through a light spring, at a fixed distance.
- **Stops at walls:** each frame the game's own camera collision sphere is swept, with the game's own collision routine, from the point the camera looks at out to where the camera should be. The camera stops where it first touches something, floors included, so you can look up from low down.
- **Controls follow the view:** the view's direction is copied into the game's camera, so Ed runs where you look, even right after a big turn.
- **Returns behind Ed when idle:** leave the mouse alone for `ReturnDelaySeconds` and the camera glides back behind Ed at the default height, once, until you move the mouse again. Your Camera Angle and Look keys keep working.
- **Mouse look in Look mode:** while Look (first person) is held, the mouse turns Ed left and right, and the view follows him as it does with the movement keys. It also tilts the view up and down. The movement keys no longer move the view while you look (`LookKeys`). When you let go after turning, the camera comes back behind the direction you were looking (`LookSetsCamera`).
- **F8** switches the mouse camera on or off while you play.

### Controls (`[Controls]`)
- **Mouse buttons in the Controls menu:** the left, right and middle mouse buttons can be bound to the game's actions in its own Controls menu, like keys: choose an action, then click (for example right click for Look, left click to attack). The menu shows them as `L Mouse` / `R Mouse` / `M Mouse`. The left click that chose the action is never taken as its binding: let go, then click. Clicking in the menus works as before; pressing a key there later puts the action back on a key.
- The game's input engine reads the mouse button itself; the mod only lets its menu, its key names and its options file handle it.
- **Saving:** `Current.cfg` keeps the key each mouse-bound action had before, so it stays valid without the mod. The mouse bindings are kept in `TTQoL-controls.ini` in the game folder, written whenever the game saves its controls.
- **Scroll dialogue with the movement keys:** the keys that move Ed forward and back also scroll the dialogue text, not only the arrow keys.

### Menu (`[Menu]`)
- **Scroll arrows on the Load Save screen:** the save's name is shown as `( NAME )`, with yellow, wobbling arrows and the name standing still, so it's clear that Left and Right switch between saves. (The menu font has no `<`; its `(` and `)` look like arrows.) Only the text on screen changes; the saves and their names are untouched.

### HUD (`[HUD]`)
On a screen wider than 4:3, Tonic Trouble Fix widens the view, but the HUD keeps its 4:3 places and sits pulled in from the sides. This module moves each HUD object out by the width the screen gained, so it keeps its distance from its own edge at any resolution. Sizes don't change, and at 4:3 nothing moves. Menus, dialogue text and other text that spans the middle of the screen are left as they are. The dialogue box is narrowed to the width of its text.

## Install
Copy `build\winmm.dll`, `build\TTQoL.dll` and `TTQoL.ini` into the game folder (for example `C:\Ubisoft\Ed`), then start the game. No game files are changed.

## Remove
Delete `winmm.dll` and `TTQoL.dll` (and optionally `TTQoL.ini` and `TTQoL.log`) from the game folder.

## Changing things while the game runs (hot reload)
`winmm.dll` is a small loader that stays loaded. Everything else is in `TTQoL.dll`. When `TTQoL.dll` or `TTQoL.ini` in the game folder changes, the loader loads a fresh copy (`TTQoL.liveN.dll`, cleaned up automatically) within about a second, between two frames, and every module's state carries over. So:
- **Settings:** edit `TTQoL.ini` in the game folder and save.
- **Code changes:** `.\build.ps1 -Toolchain <llvm-mingw> -Deploy` builds and copies the core in.
- **Loader changes** (`loader\`, `include\`) need a game restart.
- `TTQoL.log` records each reload (`core loaded (files changed)`). A broken or mismatched core is refused, and the previous one keeps running.

## Settings (`TTQoL.ini`)
Each module has its own section, with `Enabled=0` to switch it off.

### `[General]`
| Setting | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | 0 turns the whole mod off (read at game start) |
| `Log` | 1 | Writes `TTQoL.log` in the game folder |

### `[Camera]`
| Setting | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | 0 switches the camera module off |
| `Sensitivity` | 0.15 | Degrees of camera turn per mouse count |
| `InvertX` | 0 | 1 flips the left/right direction |
| `ToggleKey` | 119 (F8) | Windows virtual-key code for on/off |
| `TiltSensitivity` | 0.15 | Degrees of tilt per mouse count (up/down). 0 turns tilt off |
| `InvertY` | 0 | 1 flips the up/down direction |
| `PitchMinDeg` / `PitchMaxDeg` | -40 / 70 | Tilt limits: camera angle above its aim point. The game's own is about 26. Below 0 the camera goes under the aim point so you look up; the floor pulls it in close |
| `DirectCamera` | 1 | 1 = the mod draws the camera itself (turn and tilt applied directly, spring follow, fixed distance). 0 = the older mode (the game's camera, turned and tilted) |
| `CameraDistance` | 7 | Distance from the aim point (the game's own at rest is about 6.7) |
| `DefaultPitchDeg` | 26 | Height angle with no tilt |
| `FollowSmoothing` / `FollowSmoothingVertical` | 0.08 / 0.2 | Spring smoothing time of the follow, in seconds (0 = locked to Ed) |
| `FollowMaxLag` | 0.5 | The follow never trails Ed by more than this many units, so on lifts and moving platforms the camera rides along with him |
| `GlideMaxDegPerSec` | 120 | Top turn speed for camera turns that don't come from the mouse (the game's own swings, Camera Angle key, idle return). 0 = no limit |
| `DistanceHoldSeconds` | 0.4 | After a wall pulled the camera in, wait this long before easing back out (stops pumping in and out past bars and ledges) |
| `DistanceReturnSeconds` | 0.5 | Then the time to ease back out |
| `CameraCollision` | 1 | Stop at walls by sweeping the game camera's collision sphere along your line of sight (the game's own collision routine). Takes over from `GameCollision` when available |
| `GameCollision` | 1 | Fallback: pull in when the game's own camera is pushed in by a wall (under 60% of its wanted distance) |
| `CollisionMaxAngleDeg` | 30 | Fallback only: a pull-in counts only when the game camera is within this angle of your line of sight |
| `ApproachSpeed` | 1.5 | Fallback only: while Ed runs towards the camera faster than this (units/s), the game camera's distance is ignored (the game swings its camera round through him then). 0 = always use it |
| `SyncGameCamera` | 1 | Copy the view's direction into the game's camera every frame, so Ed runs where the view faces |
| `SyncLocalMatrix` | 1 | Also copy it into the camera's own (local) matrix. Without this, the movement keys point the wrong way for up to a second after big turns |
| `SyncCameraPosition` | 0 | 1 = also copy the camera's position into the game camera. 0 = direction only; the game places its camera itself |
| `ReturnDelaySeconds` | 4 | How long after your last mouse movement (either direction) the camera glides back behind Ed and to the default height (`DefaultPitch`), once until you move the mouse again. The game's own swing back behind Ed is also held off until then. 0 = no return of the mod's own; the game's own timing. The Camera Angle key is not delayed |
| `CameraAngleKey` | 100 (Num4) | Your Camera Angle key, so its swings are followed at once |
| `InstantTurn` | 1 | Older mode only: the drawn view turns with the mouse at once, while the game camera glides after it |
| `LeadSeconds` | 0.25 | Older mode only: how far ahead the camera aims while you turn, to cancel the game's ~0.3 s camera smoothing |
| `BehindAngleDeg` | 98.6 | Calibration: where "behind Ed" is relative to his facing |
| `PauseInCutscenes` | 1 | 1 = the mouse camera pauses during cutscenes and scripted camera shots (the game's camera looks at someone other than Ed, or is in a state never used in play) and takes over again at the next mouse move afterwards |
| `MouseLook` | 1 | 1 = in Look mode (first person) the mouse turns Ed and tilts the view. `InvertX` / `InvertY` apply |
| `LookSensitivity` | same as `Sensitivity` | Degrees per mouse count in Look mode, both directions |
| `LookPitchMinDeg` / `LookPitchMaxDeg` | -80 / 80 | Up/down limits of the Look view (negative = down). The game's own keys reach about -79 / +71 |
| `LookKeys` | 0 | 1 = the game's own keys (movement keys, arrows, pad) also keep turning and tilting the Look view. 0 = only the mouse does, while `MouseLook` is on |
| `LookSetsCamera` | 1 | After you turned while looking, the camera comes back behind the direction you were looking. 0 = back to where it was before Look |
| `BlockGameMouse` | 0 | 1 hides mouse movement from the game itself |
| `TraceCameraWrites` | 0 | Research aid: 1 = for 3 s after loading, log which game code writes the camera's position (CPU debug registers; watches only) |

### `[Controls]`
| Setting | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | 0 switches the Controls module off (mouse-bound actions then fall back to their earlier keys) |
| `LeftMouse` | 1 | 1 = the left mouse button can be bound too (let go of the click that chose the action, then click). 0 = never; an action on it goes back to its earlier key |
| `ScrollWithMoveKeys` | 1 | 1 = the keys that move Ed forward / back also scroll the dialogue text (the arrow keys still do) |
| `NoJumpOnDialogueClose` | 1 | 1 = the jump key or button that closes a dialogue doesn't also make Ed jump; let it go, then jump |

### `[Menu]`
| Setting | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | 0 switches the Menu module off |
| `SaveArrows` | 1 | 1 = the Load Save screen shows the save's name as `( NAME )` with yellow, wobbling arrows and a still name, a hint that Left / Right switch saves. Display only; a name too long for the box is shown as before |

### `[HUD]`
| Setting | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | 0 switches the HUD module off (the HUD as the game draws it) |
| `CenterZone` | 0.35 | HUD objects this close to the middle (fraction of the half-width, in the 4:3 layout) are not moved |
| `EdgeInset` | 2 | Pulls the moved HUD back in from the screen's edges, in percent of the screen width. 0 = all the way out (the 4:3 distance from the edge); it never goes further in than the game's own place |
| `FitDialogueBox` | 1 | 1 = the dialogue box is only as wide as its text, and only as tall as short text (never taller than the game's box). 0 = the game's box, 90 % of the screen width |
| `DialogueBoxPadding` | 25 | Space between the dialogue text and the box's sides, in percent of the box's height |
| `LogObjects` | 0 | Research aid: 1 = a moment after loading, log every HUD object of one frame and how far it is moved |

## How it works
- **Loader (`loader\`, built as `winmm.dll`).** A proxy: all 193 winmm functions jump straight to the real system `winmm.dll`, which is how the game loads the mod. A background thread waits until the copy-protected game has unpacked itself and checks byte signatures to confirm this exact exe. It then installs two hooks:
  - `GetDeviceState` on the game's DirectInput mouse, through the device's vtable, so no game code is patched;
  - the game's 23-byte view-matrix copy routine at `0x442130`, replaced through a 5-byte jump by one that does the same copy and then lets the modules adjust the gameplay view. The jump is only installed if the routine's bytes are exactly as expected.

  It also detours game functions the core asks for (`hook_function` in `include\core_api.h`): only if their first bytes are exactly as expected, and for the rest of the session, so a hot-reloaded core finds them in place. It owns hot reload, the log, and a state block that survives reloads.
- **Core (`core\`, built as `TTQoL.dll`).** Runs the modules: it reads each module's `Enabled`, gives each one its slice of the state block, and passes every hook event on to every running module.
- **Modules (`modules\<name>\`).** Each implements the small interface in `core\module.h`: `init`, `shutdown`, `mouse` (once per frame, on the game thread), `view` and `hook` (a game function it detoured with `game_hook` was called), plus its ini section.

## Project layout
| Path | What |
|---|---|
| `loader\` | The `winmm.dll` loader and proxy (`winmm_stubs.S`, `winmm.def` and `winmm_names.h` are generated by `tools\gen_winmm_proxy.py` from `tools\winmm_exports.tsv`) |
| `include\` | Shared by loader and core: `core_api.h` (the interface between them) and `common.h` (safe memory access, game addresses) |
| `core\` | `core.c` (module runner, ini helpers) and `module.h` (the module interface) |
| `modules\camera\` | The camera module |
| `modules\controls\` | The Controls module (mouse buttons in the game's Controls menu) |
| `modules\hud\` | The HUD module (HUD in the screen's corners on wide screens) |
| `tests\` | `core_test.c` loads the core twice, as a hot reload does, and checks that module state carries over, that a mismatched interface is refused, the Controls module's binding, menu name and save conversion on a fake action, and that it takes a binding back from `TTQoL-controls.ini` after losing its state. `proxy_test.c` checks that the proxy passes winmm calls through |
| `docs\research\` | Research notes: the camera research brief, the memory map, and the controls, Look mode, Load Save menu, HUD, dialogue and cutscene (camera state) research |
| `TTQoL.ini` | Settings template |

## Build
Needs [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (any recent release; the 32-bit `i686-w64-mingw32-clang` is used).
```powershell
.\build.ps1 -Toolchain <path to llvm-mingw> -Test
```
This builds `build\winmm.dll` and `build\TTQoL.dll`, and with `-Test` runs both tests. `-Deploy` also copies `TTQoL.dll` into the game folder (`-GameDir`, default `C:\Ubisoft\Ed`).

## Adding a module
1. Create `modules\<name>\<name>.c` with a `const qol_module <name>_module = { "<Name>", sizeof(state), init, shutdown, mouse, view, hook };` (see `modules\camera\camera.c`).
2. Declare it in `core\module.h` and add it to `g_modules` in `core\core.c`.
3. Add a `[<Name>]` section to `TTQoL.ini` and to this README.

To change what a game function does, detour it from the module's `init` with `game_hook` (no loader change needed). For a new kind of event the loader doesn't provide, add it to the loader and to `include\core_api.h`, and bump `CORE_API_VERSION`.

## License
Copyright (C) 2026 the Tonic Trouble QoL mod contributors.

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for the full text.

The mod contains only original code. It includes no files or code from Tonic Trouble; you need your own copy of the game. Tonic Trouble is a trademark of its respective owner; this project is not affiliated with or endorsed by Ubisoft.
