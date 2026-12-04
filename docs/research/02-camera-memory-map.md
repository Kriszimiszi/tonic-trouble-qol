# Task 2: Camera memory map

Written 2026-12-03. Applies only to the English retail `TonicTrouble.exe` (SHA256 `37631F2F…`), image base `0x400000`, running with Tonic Trouble Fix 1.0.0. Heap addresses change every run. Only the static addresses (`0x4…`/`0x8…`) and the offsets are stable.

**How this was found**
- **Static code:** read from a copy of the game taken from memory while it ran. The file on disk is encrypted by copy protection. Disassembled with Capstone.
- **Live values:** read from your running game, plus a 75-second recording of camera memory and keyboard state while you used the camera keys.

Nothing was written to the game.

---

## 1. Pointer chain (all confirmed live)

| What | How to reach it | Notes |
|---|---|---|
| Camera slot table | `[0x8C2684]` | Up to 2 slots, 8 bytes each. Slot *i* is at table + (i−1)·8. Byte `+5` of a slot is an "active" flag. Getter: `0x424950` |
| Camera object | `[[0x8C2684]]` (slot 1) | Engine "super-object" |
| Camera world matrix | `[cam + 0x24]` | See matrix layout below |
| Camera actor | `[cam + 0x04]` | Fields: `+0x0` 3D data, `+0x4` game info, `+0x8` dynamics, `+0x10` camera data, `+0x14` mechanics/collision state |
| Camera data block | `[actor + 0x10]` | `+0x0..+0xC`: four settings sets. `+0x10`: the object the camera follows (Ed). `+0x1C`: render camera. `+0x2C..+0x3C`: look-mode target points |
| Ed (camera target) | `[[actor + 0x10] + 0x10]` | His world matrix is at `+0x24` too. Upright, so his rotation is a turn around Z only |
| Render camera | `[0x4EADC4]` (also `[actor+0x10]+0x1C`) | Rebuilt every frame from the camera object; see section 3 |
| Camera position copy | `[actor + 0x14] + 0x12C` (x, y, z) | Updated continuously |

**World matrix layout** (camera object and Ed): `+0x00` matrix type, `+0x04/08/0C` position x/y/z, `+0x10..+0x33` 3×3 rotation, `+0x34..+0x57` a second 3×3 (rotation including scale; identical here). **Z is up.**

## 2. Camera settings sets (`[[actor+0x10] + 0x0 / 0x4 / 0x8 / 0xC]`, 0xA4 bytes each)

Sets 1 and 3 update during play; sets 0 and 2 stayed constant. All values are 32-bit floats unless noted.

| Offset | Meaning | Evidence |
|---|---|---|
| **`+0x40`** | **Target orbit angle, radians, world space.** 0 means "follow Ed normally". Pressing Camera Angle (Num4) sets it, and the camera glides until it sits at **angle + 34.6°** (measured as camera-around-Ed angle from +X). It goes back to 0 when Ed walks or Look is used | Recording: first changed at 5.95 s (first Num4 press). Settled offset −34.6/−34.7° on every press |
| `+0x30..+0x3C` | Four distances (sample values 6.7 / 7.3 / 5.0 / 8.5, rising to ~10–13.5 while moving) | Change every frame, with speed |
| `+0x2C` | 1.35 normally, 1.40 in Look mode | Probably a vertical-angle or height setting; not confirmed |
| `+0x14`, `+0x20` | −0.13 and −3.0 in normal mode, 0 in Look | Look-mode switches |
| `+0x44`, `+0x48` | 0.15 / 0.45–0.60 | Speed settings |
| `+0x70..+0x80` | 1→25, 1→10, 2→10, 5→10 when Look starts | Look-mode speeds |
| `+0x90..+0xA0` (ints) | Mode/state flags that change with Look and Camera Angle. **`+0x98` is the camera state** (0 Normal, 2 Doom = Look mode, 3 Fixed Target = dialogue and some free play, 0x65 Computed Normal, ...; see `08-cutscene-research.md`) | `+0x98` decoded from the game's camera-info display; the rest not decoded |

**Measured camera geometry** (standing still): about 6.0–6.7 units behind Ed horizontally, 4.3–4.6 up, pitch about 34–35°. In Look mode the camera moves to Ed's head (0.1 behind, 1.45 up).

## 3. Code that runs every frame

| Address | Role |
|---|---|
| `0x40DCC0` | Main loop. Calls `0x40DE70` |
| `0x40DE70` | One engine frame. Calls `0x40EA30` (also called from `0x40EEAE`) |
| `0x40EA30` | Viewport update. Calls `0x424A90` for each active camera slot |
| `0x424A90` | **Builds the render camera** from slot *n*'s camera object: reads `[cam+0x24]`, inverts it, copies it into the render camera (via `0x442130`), then sets field of view (`0x442150`) and projection (`0x442190` → `0x442210`) |
| `0x442130` | Copies a 0x58-byte matrix into render camera `+0x0C` |
| `0x442150` | Sets field of view: render camera `+0x64` = X, `+0x68` = X × aspect |
| `0x442210` | Projection setup. Hooked by Tonic Trouble Fix for widescreen field of view |

**Render camera layout** (`[0x4EADC4]`): `+0x08` mode (103), `+0x0C..+0x63` view matrix (position at `+0x10`), `+0x64/+0x68` field of view in radians (1.786 / 1.220 at 1920×1080), `+0x6C/+0x70` near/far (0.25 / 10000), `+0x84/+0x88` screen centre.

## 4. Controls (from your recording and the game's input tables in memory)

- **Camera Angle = Num4** on your keyboard. Tap or hold it to swing the camera around Ed (about 30–60° per tap, more while held). In memory it's the keyboard `Camera_Key` action. The gamepad has a separate `CameraAngle_Pad`.
- **Look = Num0**. Hold it for a first-person view from Ed's head. The arrow keys then turn Ed himself.
- Other camera input actions in memory: `BT_Camera_Repositionne` (reset behind Ed), `BT_Camera_SwitchMode`, `BT_Camera_SpeedUp`, `BT_Camera_LookUp/Down/Left/Right`, `BT_Camera_Num1..6`.
- The game has **no built-in camera tilt (pitch) control** outside Look mode.
- **How input is read** (2026-12-04): every device goes through `GetDeviceState` on the device table at `0x5117E4` (stride 0x254; `+0` first interface, `+4` second, `+8` nonzero = use the second). There are no `GetDeviceData` (buffered) calls. Mouse: 16-byte `DIMOUSESTATE` at `0x478F12`. Keyboard: the 256-byte key array (DIK index, 0x80 = held) at `0x4798B7` / `0x4798CB`. Joysticks: 0x50 bytes at `0x47A14D` / `0x47A162`. Seen live: entries 0-3 use one vtable (second interface), entries 4 (mouse) and 5 share another. Key bindings are not applied there but in the input actions (section 8).

## 5. What this means for task 3 (mouse-look DLL)

- **Turning (left/right):** the most promising route is to **write the target orbit angle at settings `+0x40`** (sets 1 and 3) from mouse X movement, once per frame. The game's own camera logic then glides there and keeps its wall collisions. To start from the current view, initialise from the measured orbit angle minus 34.6°.
- **Per-frame hook:** `0x40DE70` (once per engine frame) or `0x424A90` (just before rendering). Either can be found with a byte pattern, the same way Tonic Trouble Fix finds its addresses.
- **Tilt (up/down):** no tilt angle found yet. Options to test: the settings at `+0x2C` and the distances at `+0x30..+0x3C` (changing height and distance tilts the view), or rotating the final camera matrix just before `0x424A90` uses it. That last option only changes the picture, not Ed's controls.

## 6. Tilt step A results (2026-12-03, mod off, Ed standing still)

Method: small Python scripts (not in the repo) that wrote a field at 100 Hz, wrote it in a busy loop (also at absolute addresses), and searched memory for values (read-only).

- **Geometry:** the camera looks at an **aim point = Ed's origin + `+0x2C` (1.35) up**. It sits **`+0x30` (≈6.7) from the aim point**, at about **25.8° elevation** above it. The view's own pitch matches (25.6° down, camera matrix row 1 z = 0.432; row 1 points from the view back towards the camera, so it's the negative view direction). Seen from Ed's feet, the camera sits about 35° up.
- **`+0x2C` = aim height.** The game doesn't overwrite it. Changing it moves the camera and the aim point up or down together, so the view does **not** tilt. Its effect on the angle seen from Ed's feet is only ±1.9° for ±0.3.
- **`+0x30` = distance to the aim point.** The game rewrites it every frame. Busy-loop writes do win: 10 gives a distance of 9.99, but 4 had no effect (probably a minimum or collision limit). The elevation stays 25.8° either way.
- `+0x34/38/3C/44/48`: no effect on elevation or distance, even with busy-loop writes. `+0x48` = 0.45 (25.8° in radians), but that's a coincidence: writing it does nothing.
- **Static mirrors of the settings:** `0x522300` is an exact live copy of set 1 (31 code refs, e.g. `push 0x522300` around `0x424D1F..0x425013`). `0x51BE60` is a working copy with different distances (2 refs at `0x4A526F/74`). Its `+0x48` (`0x51BEA8`) is read by x87 code at `0x4A497B/94/9C`. Writing `+0x48` in either copy changed nothing.
- **Conclusion:** no settings field controls the elevation. It seems to be computed in code (not found yet; candidates are around `0x4A4900` and the `0x424D00..0x425100` block). Step A would need disassembly to go further; step B (tilt the drawn view) doesn't.

## 7. Camera matrices and collision (2026-12-04, found while fixing the direct camera)

- **Two matrices on the camera superobject.**
  - `[cam+0x24]` is the global matrix: the pose that gets drawn.
  - `[cam+0x20]` is the local matrix. It sits inside the camera actor's first data block (`[[cam+4]+0x00] + 0x18`) and has the same 0x58 layout (type, position, 3x3 and a copy).
  - Ed's movement keys follow the local matrix. Unsynced, it trails the drawn view by up to 80° and about 0.5 s. The mod writes the view's direction into both matrices (`SyncLocalMatrix`). Position isn't needed for the controls (`SyncCameraPosition=0`).
- **mech+0x12C** is not the camera logic's working position. It belongs to the object's sector bookkeeping and is written at `0x42C929`, inside `0x42C860` (the sector update).
- **The game camera is not a wall probe.**
  - When Ed runs towards it, it swings round to get behind him, through or past him.
  - If you write a position into it, it moves back out only slowly, about 0.6 units/s.
  - If you place it behind a wall, it doesn't notice the wall.
- **Collision routine `0x43C070`:** `int __cdecl f(out[0x80+], superobject, matrix_from, matrix_to)`.
  - It sweeps the object's collision sphere between the two matrices: one pass over the static world (mode 1) and one over dynamic objects (mode -2).
  - It returns 1 on a hit. In `out`:
    - +0: kind (1 = static, 2 = an object)
    - +8: fraction along the sweep (0..1)
    - +0x0C: normal
    - +0x18: contact point
    - +0x6C: superobject hit
  - Its collision report sits in a global at `0x50F0C0`: `0x4602B0` resets it and `0x460360` reads it.
  - The mod checks the routine's first 11 bytes, then calls it once a frame with the camera superobject, from the look point out to the wanted camera position (`CameraCollision`). Verified hitting level walls, not Ed.
- **How it was found:** `TraceCameraWrites=1` puts hardware write breakpoints (DR0–2, on the game thread, with a vectored handler) on the camera position fields for 3 s. It logged the writing instructions and their return addresses. The exe on disk is encrypted, so the code around those addresses was disassembled from the live process.

## 8. Input actions and the Controls menu (2026-12-04, for the Controls module)

- **Action table:** `[0x93EDEC]`, `[0x93EDE8]` entries (163 here), 0x1C bytes each: `+0` keyword count, `+4` → keywords, `+8` script name, `+0xC` name in `Current.cfg` (only for actions the Controls menu can change, e.g. `Camera_Key`), `+0x10` state (frames held, negative = frames released), `+0x14` analog value.
- **Keywords:** 8 bytes each (a 16-bit code or value, then flags: 0 for codes, `0x00FF0000` for values), in prefix order. Codes, from the name table at `0x4E0260..0x4E044C`: `F001` And, `F002` Or, `F004` KeyJustPressed, `F006` KeyPressed (+ DIK), `F00A` / `F00B` action on / off (+ action pointer), `F00E` pad direction, `F010` joystick axis, `F01A` JoyOrPadPressed (+ pad, button), `F01C` / `F01D` mouse axis, `F01E` / `F01F` / `F020` MouseJustPressed / JustReleased / Pressed (+ button: 3 left, 4 right, 5 middle, 6 other), `F021..F024` cheat sequences.
- **Look:** `BT_Camera_Look` = And(not ?, Or(`Camera_Key`, `Camera_Pad`)). `CameraAction` = Or(`Camera_Key`, `Camera_Pad`, Num0) blocks jumping while looking. So rebinding `Camera_Key` moves Look.
- **One-key actions** the menu changes are `{F006, DIK}` or `{F01A, pad, button}`. The game's own menu actions use `{F020, 3/4}` (`MenuLeftMouseButton` / `MenuRightMouseButton`), the same size as a key, and the input engine evaluates it everywhere.
- **Controls menu code** (all cdecl):
  - `0x44A240(action, mode)`: called once a frame while the menu waits for a key. Handles only `F006` (scans the bindable keys at `0x4DFCE4` for one just pressed) and `F01A`; writes only the value word. `mode` 1 (the menu's) swaps a clash: the other action gets the old key (clash search `0x44A1D0`). Returns 1 when bound. Called from `0x413106`.
  - `0x44A470(action)`: the key's name for the menu (12-byte records `{code, name, name}` at `[0x93F20C]`); anything but `F006` / `F01A` returns garbage. The menu copies the text (`0x4CE9E0`, a strcpy).
  - `0x44A790(file)` / `0x44A8D0(file)`: write / read `Current.cfg` (encrypted on disk): per action its name, then 2 bytes for `F006`, 4 for `F01A`, nothing otherwise. The reader uses the action's keyword type at load time, so any other type would shift every later value.

## 9. Look mode (first person) (2026-12-04, for mouse look)

Found from read-only recordings while the Look key was held with the turn and up/down keys, a memory scan, and two one-off write tests (restored afterwards).
- **Turning:** the left/right keys turn Ed himself at 100°/s. His dynamics block (`[[Ed+4]+8]`) holds the turn speed at `+0x168` (±1.7453 rad/s) and **his heading at `+0x184`**: radians, 0..2π, equal to the angle of his matrix's first row.
- **The game rebuilds from the heading every frame.**
  - Ed's matrices and the first-person view are rebuilt from it in the same frame. The view's yaw is the heading − 90°.
  - Writing the heading turns Ed and the view at once, and it sticks. A value past 2π was also accepted.
  - Writing Ed's matrices (local and global) or the camera's is undone the next frame.
- **Up/down:**
  - Each Look starts at −9° (the view's pitch, negative = down). The keys move it at about 150°/s, with a short ramp, between about −79° and +71°.
  - The camera pivots a little around Ed's head as it tilts: it sits about 1.0–1.5 above his origin.
  - No float holding the pitch was found: no angle in radians or degrees, no sine, no copy in the camera's blocks (`[actor+0/4/8/0x14]`), its data block or its settings sets. Only the camera's and the render camera's matrices change.
  - Writing the camera's matrices with another pitch is undone the next frame. So the pitch is kept somewhere not yet found; the game's AI variables are the likely place.
  - The mod therefore draws the mouse's share of the pitch on top of the game's, about the eye, in the view copy, as it does for the third-person tilt.
- **Camera data block `+0x2C..+0x40`:** two points, about 0.6 apart along Ed's facing. They are written only outside Look.
- **The Look keys:** there are input actions `BT_Camera_LookLeft/Right/Up/Down`, each And(ActionOff ?, Or(arrow key, Or(movement key action, pad direction, stick))). Switching only those off still left the movement keys turning Ed in Look. So Look turns by the general movement actions `Button_Left/Right/Up/Down` (Or(movement key action, pad direction, stick)), at least for turning.
- **How actions are evaluated** (`0x44A600` loop, once a frame):
  - Every action whose byte `+0x18` is 1 goes through `0x44B2C0`.
  - That clears `+0x14` and evaluates the keyword list at `+4`; a NULL list is "off", like the game's own empty `Button_Kick`. The count at `+0` isn't used there.
  - `+0x10` then counts frames held up, or frames released down.
  - The mod's `LookKeys=0` sets `+4` of those eight actions to NULL while Look is held, and puts it back afterwards.

## 10. Lifts (2026-12-04, from the mod's log during one lift ride; not a dedicated experiment)

- **The lift is a dynamic object to the collision sweep.** `0x43C070` reported kind 2 hits on one superobject (the lift) during the whole ride, including its underside (normal `0, 0, -1`, contact point above the look point) when the look point trailed below Ed.
- **A lift shaft keeps the sweep busy.** About 80% of frames hit something (shaft walls as kind 1, the lift as kind 2), and the hit fraction jumped between about 0.1 and 0.9 from frame to frame. An instant pull-in with a short ease-out therefore pumps the camera in and out several times a second.
- **The lift moved Ed up about 5–6 units/s.** A follow spring with a 0.2 s smoothing time then trails him by over a unit. The mod caps the trail (`FollowMaxLag`) and holds a pull-in before easing out (`DistanceHoldSeconds`).
- **The game turns its camera target on the lift.** With the mouse still, the orbit target angle (`+0x40`) changed in steps of up to 20–45°, 10–20 times per 5 s. The mod caps how fast it follows such turns (`GlideMaxDegPerSec`).
- **The aim height (`+0x2C`) read 0 now and then during the ride,** not only in dialogue. `direct_aim_height` keeps the last good value.
- That level ran at about 30 fps (150 frames per 5 s).

## Open questions (to settle during task 3 testing)

1. Does a written `+0x40` stick, or does the game reset it to 0 the moment Ed moves? The recording shows a reset to 0 on walking. The mod may need to write it every frame, or hook the code that resets it.
2. Does Ed's movement follow the turned camera (camera-relative controls)?
3. What exactly is the 34.6° offset (probably the camera's aim point versus Ed's origin)? Calibrate at runtime.
4. The code that writes `+0x40` hasn't been located yet. A memory-write breakpoint during testing would find it.
5. Scripted camera zones: which state flag (`+0x90..+0xA0`) marks them, so the mod can step aside? **Partly answered:** the camera state at `+0x98` (`08-cutscene-research.md`). Dialogue and some free play use Fixed Target. A cutscene was told apart by the camera's target, which was not Ed (`[0x8BD7B4]`).
6. Lifts: why does the aim height (`+0x2C`) drop to 0 for a moment, and is the game's turning of its camera target on a lift a scripted camera zone or its normal swing back behind Ed?
