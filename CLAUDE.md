# Tonic Trouble QoL: notes for Claude

A modular quality-of-life mod for the 1999 PC game Tonic Trouble (English retail exe, with Tonic Trouble Fix 1.0.0). Read `README.md` for what it does, the layout and the settings. Read `docs/research/02-camera-memory-map.md` before touching game memory. Machine-specific paths (toolchain, Python, game folder) are in `CLAUDE.local.md` when it exists.

## Ground rules
- **The user launches the game for every test.** Never start `TonicTrouble.exe` yourself.
- **Ask before any download.** State the file name, source and size.
- **Back up before changing anything in the game folder,** for example `TTQoL.ini` → `TTQoL.ini.pre-<change>`.
- **Never use TTLauncher.** It swaps the game exe and deletes files it didn't put there.
- **Don't touch Tonic Trouble Fix's files:** `msacm32.dll`, `dinput.dll`, `dinput8.dll`, `dxwrapper.dll`, `ttconfig.exe`.
- **The mod contains only original code.**
  - Never copy game code, game files or memory dumps into the repo.
  - Short byte signatures used to recognise the exe are the only exception.
  - Anything that saves the game's decrypted code to disk stays in `private/` (git-ignored).
- **Writing the running game's memory is OK for experiments,** but only for specific known fields, and only while the user is in the game and expecting it. Restore the original values afterwards.
- **Calling a game function is a new kind of risk.**
  - Check its first bytes first (see `SWEEP_SIG` in `modules/camera/camera.c`).
  - Tell the user it could crash the game, so they can save before you deploy.
- **Tell the user what each test needs from them,** for example "stand near a wall, click Ready". They play and report how it feels; tune by their feel.
- **This repo is public.**
  - No personal paths, names or machine details in committed files. Those go in `CLAUDE.local.md`.
  - No logs, recordings or binaries; `.gitignore` covers them.

## Build, test, deploy
- `.\build.ps1 -Toolchain <llvm-mingw> -Test` builds `build\winmm.dll` (loader) and `build\TTQoL.dll` (core and modules), then runs both tests. It must print `PASS` twice.
- `-Deploy` copies `TTQoL.dll` into the game folder.
  - The running game hot-reloads it within a second, and each module's state carries over.
  - Check `TTQoL.log` in the game folder: a `core loaded (files changed)` line, then the module's settings lines.
- Settings changes go live the same way: edit `TTQoL.ini` in the game folder.
- **Loader changes need the game closed.** That covers `loader\`, `include\` and `CORE_API_VERSION`.
  - Back up `winmm.dll` and the core in the game folder first, then copy both new files.
  - The user restarts the game.
- **Research scripts are not in the repo.** On the original PC they are in `private\research-tools\` (git-ignored); elsewhere write new ones as needed.
  - Run them with `python -I`.
  - They only read game memory, except the `*_experiment.py`, `tilt_*` and `step_*` scripts, which write known settings fields and restore them.
  - `dis.py` disassembles the live process: the exe on disk is encrypted. It needs a Python environment with `capstone`.

## Architecture in one breath
- **The loader** (`winmm.dll` proxy) waits for the game to unpack, checks signatures, and hooks DirectInput mouse `GetDeviceState` and the view copy at `0x442130`, and detours any game function the core asks for (`hook_function` → the core's `core_hook`; signature-checked, permanent for the session, so new detours need no loader change). It owns hot reload and a 4 KB state block.
- **The core** (`core/core.c`) gives each module in `g_modules` its own slice of that block and fans the hook events out to every running module.
- **A module** implements `qol_module` (`core/module.h`) and reads its own `[Section]` of `TTQoL.ini` through `ini_int` / `ini_double`. It detours game functions from `init` with `game_hook` and handles them in its `hook`.
- **Rules:**
  - Change a module's state struct → change its `STATE_MAGIC`.
  - Change `include/core_api.h` → bump `CORE_API_VERSION`.
  - New settings go in `TTQoL.ini` and the README table.

## What is known about the game (details in docs/research/02-camera-memory-map.md)
- **Camera:**
  - `cam = [[0x8C2684]]` (camera superobject); actor `[cam+4]`.
  - Global matrix `[cam+0x24]`: the drawn pose. Local matrix `[cam+0x20]`: the pose the game's camera logic keeps. **Ed's movement keys follow the local matrix.**
  - Matrix block layout, 0x58 bytes: +0 type, +4 position, +0x10 3x3, +0x34 copy.
- **Camera settings sets** `[[cam+4]+0x10] + 4 / + 0xC`: +0x2C aim height, +0x30 distance, +0x40 orbit target angle, +0x98 camera state (0 Normal, 2 Look, 3 Fixed Target = dialogue and some free play, 0x65 Computed Normal; a cutscene turns the target away from Ed; `docs/research/08-cutscene-research.md`).
- **Ed:** `[[[cam+4]+0x10]+0x10]` (the camera's target; in cutscenes it is another character). The player's own superobject is `[0x8BD7B4]`. His heading (radians) is at `[[Ed+4]+8] + 0x184`; writing it turns him, and in Look mode the view too (memory map section 9). Writing his matrices is undone the next frame.
- **Render camera** `[0x4EADC4]`; view triplets are `(X, Z, -Y)` of the camera axes.
- **The game camera is not a wall probe:**
  - it swings through Ed when he runs at it;
  - it only moves slowly back out after being placed close;
  - it misses walls it starts behind.
- **`0x43C070(out, superobject, matrix_from, matrix_to)`** sweeps an object's collision sphere. It returns 1 on a hit, with out+8 = the fraction along the sweep. The camera module calls it once a frame.
- **Input actions** (Controls module; memory map section 8): table `[0x93EDEC]`, count `[0x93EDE8]`, 0x1C bytes each. A one-key action is the keyword pair `{0xF006 KeyPressed, DIK}`; `{0xF020 MousePressed, 3/4/5}` is the same size. The Controls menu (`0x44A240`), key names (`0x44A470`) and `Current.cfg` save/load (`0x44A790` / `0x44A8D0`) only know keys and pads.
- **Finding which code writes an address:** use `TraceCameraWrites` in `modules/camera/camera.c` (hardware write breakpoints through debug registers), then disassemble around the logged addresses in the live process (`dis.py`, see above).
