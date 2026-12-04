# Look mode research: mouse look in first person

Written 2026-12-04. Applies only to the English retail `TonicTrouble.exe` (SHA256 `37631F2F…`), image base `0x400000`, running with Tonic Trouble Fix 1.0.0. Heap addresses change every run; only the static addresses (`0x4…`/`0x9…`) and the offsets are stable. The reference tables (Look mode fields, action layout) are in `02-camera-memory-map.md`, sections 8 and 9. This document records how they were found and why the camera module handles Look the way it does.

**Goal:** while Look (first person) is held, the mouse looks around. Until now only the game's keys did, which are the movement keys.

**How this was found**
- **Read-only recordings** while the user held Look and pressed the turn and up/down keys (`look_record.py`: camera and Ed matrices, camera data block, settings sets, actor blocks, held keys).
- **A read-only memory scan** for the Look pitch (`look_pitch_scan.py`).
- **Read-only dump of the input actions** (`actions.py`).
- **Two write tests**, announced to the user and undone afterwards: rotating the camera's and Ed's matrices (`look_experiment.py`), and writing Ed's heading float (`heading_experiment.py`).
- **Testing:** the user played with each build and the module's `TTQoL.log` lines were checked.

---

## 1. What the game does in Look mode

**Facts**
- Look is on while settings set 1 `+0x20` is not 0.
- The camera moves to Ed's head within a frame or two. The view looks along the camera matrix's −Y axis.
- The left/right keys turn **Ed himself**, at 100°/s. His dynamics block (`[[Ed+4]+8]`) holds the turn speed at `+0x168` (±1.7453 rad/s) and **his heading at `+0x184`**: radians, 0..2π, equal to the angle of his matrix's first row.
- The view's yaw is the heading − 90°.
- The up/down keys tilt the view. Each Look starts at −9° (negative = down). The pitch moves at about 150°/s, with a short ramp, between about −79° and +71°.
- The camera pivots a little around Ed's head as it tilts: it sits about 1.0–1.5 above his origin.
- Two points in the camera data block (`+0x2C..+0x40`), about 0.6 apart along Ed's facing, are written only outside Look.

## 2. Turning: what a write sticks to

| Written | Result |
|---|---|
| Camera matrices (pitch rotated 25°) | undone the next frame |
| Ed's local and global matrices (yaw rotated 30°) | undone the next frame |
| Ed's heading `+0x184` (+30°) | Ed and the view turn in the same frame, and it stays |

A heading past 2π was also accepted. The game rebuilds Ed's matrices and the first-person view from this one float every frame.

**So the mouse turns Ed by adding to his heading** at the mouse read (`dx × LookSensitivity`, wrapped to 0..2π; `InvertX` applies, as in the third-person turn). Ed's collision, animations and the view all follow through the game's own code.

**Safety check:** the module only writes if the field matches the direction of Ed's matrix to within 10°, or still holds the value the module wrote last. Otherwise it leaves Ed alone and logs once. The first version allowed only a small difference and no "own last write", and skipped a few frames on fast flicks, where Ed's matrix trails the heading (logged once at 10.2° apart). With the current check, the logged mismatches in the following test session were 0.

## 3. Up/down: no pitch field found

**Facts**
- No float holding the pitch was found: no angle in radians or degrees, no sine, and no copy in the camera's blocks (`[actor+0/4/8/0x14]`), its data block or its settings sets.
- Only the camera's and the render camera's matrices change with it.
- Writing the camera's matrices with another pitch is undone the next frame.
- So the game keeps the pitch somewhere not yet found. Its AI variables are the likely place (not confirmed).

**So the mouse pitch is drawn only.** The module keeps its own offset (`dy × LookSensitivity`, `InvertY` applies) and rotates the view block about the eye after the game has copied it, as the third-person tilt does:
- With the camera's axes X (right, horizontal), Y (back) and Z (up), and `d = −(p − p0)`: `Y' = Y·cos d + Z·sin d`, `Z' = Z·cos d − Y·sin d`.
- `p0` is the game's own pitch, `p = p0 + offset`, held within `LookPitchMinDeg` / `LookPitchMaxDeg` (−80 / +80, never beyond ±89).
- The offset starts at 0 with each Look.
- The rotation is applied only while the camera is in the first-person position (within 1 unit of Ed horizontally) and the view block matches the camera's matrix.

The consequence: whatever in the game depends on the Look pitch (for example aiming, if any) still uses the game's own pitch, not the drawn one.

## 4. The keys still moved the view

**Facts**
- There are actions `BT_Camera_LookLeft/Right/Up/Down`, each And(ActionOff ?, Or(arrow key, Or(movement key action, pad direction, stick))).
- **Switching off only those was not enough:** the movement keys still turned Ed in Look (user test). Look also turns by the general movement actions `Button_Left/Right/Up/Down` (Or(movement key action, pad direction, stick)).
- The action evaluator (`0x44B2C0`, called once a frame from the loop at `0x44A600` for actions with byte `+0x18` = 1) treats a NULL keyword list (`+4`) as "off", as for the game's own empty `Button_Kick`.

**So with `LookKeys=0`** the module sets `+4` of those eight actions to NULL while Look is held, keeps the old pointers, and puts them back when Look ends, when the camera is switched off (F8), on pointer failures, when the camera object changes, and on shutdown. The records are kept in the loaded core, not in the loader's state block: on a hot reload the new core starts before the old one shuts down, and the old one restores them.

The user confirmed that this stops WASD from moving the view.

## 5. After Look

If the view direction changed by more than 1° during a Look, the third-person camera is put behind the direction that was last looked at (`LookSetsCamera=1`), and `ReturnDelaySeconds` counts from then. Otherwise the camera returns to where it was.

## 6. Side effect: Controls lost its binding on reload

Mouse look added fields to the camera module's state. The loader gives each module a slice of one state block in order, so the Controls module's slice moved and it started fresh, while the game still had Look bound to the right mouse button.

- The line in `TTQoL-controls.ini` was then refused (`Camera_Key=4,23 not applied`), because the action was no longer on its fallback key. A game save in that state could have written a mouse code into `Current.cfg`; the log showed no save.
- **Fix:** the Controls module now also takes back an action that is already on that mouse button. `core_test` covers this case (`lost_state_run`): state lost, binding still on the mouse, and a save must still see the plain key.
- The layout itself is unchanged: a module whose state changes size still resets the modules after it.

## 7. Test results (2026-12-04)

- **Offline:** `build.ps1 -Test` passes, including the new Controls test (the test maps a fake action table at the game's address).
- **In game:**
  - `mouse look: 8 of 8 Look key actions switched off while looking`.
  - Turning and tilting with the mouse worked; the user confirmed it, and later that the movement keys no longer move the view.
  - After the heading check was loosened, the log showed `heading mismatches 0` in every following Look.

## Open questions

1. Where does the game keep the Look pitch? Finding it would make the mouse pitch real instead of drawn.
2. Does anything use the Look direction's pitch (aiming, puzzles)? It would not see the mouse's share.
3. Do gamepad users need `LookKeys=1`? With 0 the pad direction and stick are switched off in Look too.
4. Not tried: Look in special states (swimming, flying, scripted scenes), where Ed's heading may be driven differently.
