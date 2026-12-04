# HUD research (widescreen placement)

Findings behind the HUD module (`modules/hud/hud.c`). English retail exe with Tonic Trouble Fix 1.0.0, measured at 1920×1080.

## Why the HUD sits pulled in on wide screens
- The HUD (Ed's head, health, arrows and the other corner elements) is a small **3D scene**. It's drawn in its own full-screen viewport through a fixed camera, not as 2D sprites in screen percentages.
- The layout was made for 4:3.
- Tonic Trouble Fix hooks the projection setup `0x442210` for every camera, including the HUD camera. It widens the horizontal field of view to the screen's aspect and keeps the vertical one (Hor+).
- So on a wider screen the HUD objects keep their 4:3 positions in camera space, and they end up inside the extra width instead of at the edges.

## Viewports and cameras
| Global | Meaning |
|---|---|
| word `0x8BE064` | Display device index |
| word `0x8BE066` | Gameplay viewport (0) |
| word `0x8BE0CC` | HUD / menu viewport (1), full screen |
| word `0x8C03A8` | Viewport 2: a strip at 75–95 % height and 5–95 % width (text box) |
| `[0x93E2C0 + 4*device]` | Device struct. `+0x6C + 4*viewport` → viewport attributes |

**Viewport attributes:**
- `+0x00` height and `+0x04` width (pixels).
- `+0x24..+0x30` edges in pixels.
- `+0x34..+0x40` edges in percent.
- `+0x50` → context; context `+0x2264` → the viewport's camera. Read with `0x4421D0(device, viewport, &camera)`; `0x43DD70` copies the attributes.

**Camera:**
- `+0x0C` is a 0x58-byte world-to-camera matrix.
- `+0x64` / `+0x68` are the horizontal / vertical field of view in radians. At 1920×1080 these are 1.786 / 1.220, and tan(h/2) / tan(v/2) = 16:9.
- `+0x84` / `+0x88` are the screen centre.

**The HUD camera:**
- It sits at a fixed pose: camera-space position = (−X, Z, 5 + Y) of world (X, Y, Z).
- Camera space is x = screen right, y = screen vertical, z = depth. The projection is screen x = x / z · scale + centre (`0x4487E1..0x448816`).

## Drawing
- `0x4460C0(viewport attributes, object, flags, …)` sends one object to a viewport, with the current matrix `[0x93E2A4]` (top of the matrix stack at `0x93C040`).
- It multiplies camera × object matrix with `0x47CB40(out, a, b)` into the GLI globals `[0x90C9FC] + 0x33504`.
- Sprites (`0x446670`) use the same result.
- `0x47B510(out, matrix, point)` transforms a point: out = T + x·C0 + y·C1 + z·C2, with the 3×3 stored column by column at matrix `+0x34`.

**Matrix type flags (`+0`):**
- `0x80`: the `+0x34` copy is valid.
- `& 0x70 == 0`: identity, translation ignored.

## HUD objects seen (1920×1080, gameplay)
- Depths are 3, 5 and 10.
- In the 4:3 layout every element sits at 0.7–0.95 of the half-width from the centre: left elements negative, right elements positive.
- Composite elements, such as bar segments, are separate objects at the same depth.

## Menus use the same viewport
- The title, options and other menu screens draw their 3D letters through viewport 1 and the same camera.
- Frame function `[0x4D9214]`:
  - `0x412C70` = menu screens;
  - `0x4289E0` = gameplay.
- In gameplay, byte `[0x8BDA80]` = 0x12 / 0x13 means an in-game menu is drawn (`0x41BB17`; it then calls `0x412E00`).
- `[0x93F320]` (current menu, returned by `0x44F240`) is set but never cleared, so it can't tell whether a menu is up.

## Text uses the same path
- The game's text (dialogue boxes, captions) and the HUD elements are both drawn glyph by glyph: the text module's letter routine `0x4CEDA0` calls `0x4460C0` with viewport attributes `[0x51C8E4]`, the glyph object, and flags `0xBFFFFFFF`. So neither the flags nor the viewport tell them apart.
- Glyphs are not drawn in reading order: all copies of one glyph object come together.
- Dialogue lines sit at depth 5, screen height about −0.63 to −0.76, and every line has letters near the middle. The HUD elements all sit at 0.7–0.95 of the half-width from the middle.

## The fix (HUD module)
- Detour `0x4460C0`. Act only in gameplay, with no in-game menu, and only for the HUD viewport's camera.
- Group objects into rows (same depth, screen height within 0.05). A new frame starts after a 4 ms pause between HUD objects.
- For each object, take its origin in camera space (x, z).
  - If |x / (z · tan43)| > `CenterZone`, and its row had nothing inside `CenterZone` in the previous frame (so a line of text stays whole), move it sideways by z · (tan_now − tan43) − 2 · inset · z · tan_now, away from the centre. Here tan43 = tan(v/2) · 4/3.
  - Make the move by temporarily adding the matching world offset (a row of the camera's 3×3) to the current matrix's translation. Call the original, then restore the translation.
- Sizes are unchanged, and at 4:3 the move is 0.
- The loader's detour table was raised from 8 to 16 slots for this module (Controls and Menu already used all 8).
