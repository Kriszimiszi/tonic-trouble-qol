# Cutscene and scripted camera research (camera state)

Findings behind `PauseInCutscenes` in the camera module (`cine_check` in `modules/camera/camera.c`): the mouse camera stands aside while the game's camera is in a scripted state. English retail exe with Tonic Trouble Fix 1.0.0, 2026-12-04.

**How this was found**
- **Static code:** the strings of the game's camera-info debug display, and the code that reads and writes the field it shows, in a copy of the running game's image (kept in `private/`, never committed). Disassembled with Capstone.
- **Live values:** read-only reads of the running game, and the mod's own `camera watch` log lines during about three minutes of play (dialogue, Look mode, walking, the Camera Angle key). No cutscene has been seen yet.

## The camera state
- **Where:** an int at `+0x98` of a camera settings set. The current set is `[[actor+0x10]+0x04]` (`set1` in the mod). Set `+0x0C` (`set3`) holds the same value.
- **Getter and setter:** `0x426EF0(set)` returns `[set+0x98]`; `0x426F00(set, state)` writes it.
  - The setter is called from about five places: the camera's set-up code (`0x426040`, writes 0), a routine that takes the state as an argument (`0x495030`, its address sits in a function table at `0x4E6F90`, so probably a script function), and three routines near `0x4A5760`, `0x4A5DC0` and `0x4A5F70` that write 0x68, 0x65 and an argument. **Game scripts change the state.**
- **The game's names** come from its camera-info display (`0x424CE0`: a byte table at `0x4254B0` then a jump table at `0x425488`, with the strings around `0x4DC078..0x4DC144`). That display only runs when the camera data block's byte `+0xCA` is 1, a debug page index that is 0 in play.

| Value | Name in the game | Seen in play |
|---|---|---|
| 0 | Normal | Walking, running, idle |
| 1 | Free | Not seen |
| 2 | Doom | **Look mode (first person).** Comes with `+0x90` = `0x00200001` and `+0xA0` = `0x27` |
| 3 | Fixed Target | **Dialogue.** See below |
| 5 | Apex Camera | Not seen |
| 6 | Fixed Camera | Not seen |
| 0x65 | Computed Normal | Comes and goes with Normal many times a second in ordinary play |
| 0x68 | Failure Visibility | Not seen |
| 0x69 | Failure Vis (No cut) | Not seen |

`0x522300` is not a camera: it is a scratch copy of the current set (0x29 dwords). `0x427200` copies the set into it, then sets flag `0x08` in the data block's word `+0xC4` and ORs `+0xC6` / `+0xC8` into its words at `+0x92` / `+0x94`. A second copy at `0x5223C0` is saved and restored by `0x427250` / `0x427280` (flag `0x20` of `+0xC4`). The debug display reads its state from `0x522300`.

## Dialogue
- About 0.5 s before the dialogue box appears, the aim height (set `+0x2C`) drops to 0 (see `07-dialogue-research.md`), `+0x90` becomes `0x80000001` and `+0x94` becomes `0x0A07`.
- About 1 s after that, the state becomes **3 (Fixed Target)**. It stays 3 until the dialogue ends: 14 s and 1 s in two dialogues seen.
- The camera's target (`[data+0x10]`, Ed) did not change, and neither did the data block's words at `+0xC4..+0xC8` (all 0).
- After the dialogue the game's own camera was lower than usual: elevation 9–10° against the mod's 26°.

## The other state words (not decoded)
- `+0x90`: `0x00000001` in play, `0x80000001` in dialogue, `0x00200001` in Look.
- `+0x94`: bit flags that change all the time in play (`0`, `0x10`, `0x401`, `0x1010`, `0x1401`), `0x0A07` in dialogue.
- `+0x9C`: always 1. `+0xA0`: `0xFF`, or `0x27` in Look.

## What the mod does
- It treats 0, 2, 0x65, 0x68 and 0x69 as gameplay. Any other state (1, 3, 5, 6 or an unknown value) pauses the mouse camera: no writes to the game's camera, the game's own view is drawn, and mouse movement is ignored.
- It resumes 0.3 s after the state is back to a gameplay one. The next mouse move then takes over from where the game's camera is, so the view does not jump.
- So in dialogue the game's own shot is shown and the mouse does not turn the camera.
- The `camera watch` log lines record every change of the state words, the camera's target and the data block's flag words, at most 30 lines per 5 s.

## Open questions
1. **Cutscenes:** which state do they use? Probably Fixed Camera (6), Fixed Target (3) or Free (1), but none has been logged yet. The `camera watch` lines will show it the first time one plays.
2. Does the camera's target (`[data+0x10]`) change from Ed in cutscenes? If it does, the direct camera would otherwise orbit the new target.
3. What do the bits of `+0x90` and `+0x94` mean? `0x80000001` / `0x0A07` may mark any scripted shot, not only dialogue.
4. Do some places in levels use Fixed Camera or Apex Camera during normal play? The mouse camera would pause there too.
