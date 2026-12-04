# Dialogue box research (box width, scrolling)

Findings behind two small features: the HUD module narrows the dialogue box to its text (`modules/hud/hud.c`, `FitDialogueBox`), and the Controls module lets the movement keys scroll the dialogue (`modules/controls/controls.c`, `ScrollWithMoveKeys`). English retail exe with Tonic Trouble Fix 1.0.0, measured at 1920×1080.

## The text viewport
- Viewport 2 (word `0x8C03A8`) is the dialogue strip: 75–95 % of the screen height, 5–95 % of its width.
- The game keeps a copy of its attributes at `0x8C03AC`, refreshed every frame by `0x43DDD0(device, viewport, 0x8C03AC, &out)`. Layout as in the HUD research (`06-hud-research.md`):
  - `+0x00` height and `+0x04` width (pixels): 218 × 1730 here.
  - `+0x24` / `+0x28` / `+0x2C` / `+0x30`: top / bottom / left / right in pixels (809 / 1026 / 95 / 1824), so the globals `0x8C03D0..0x8C03DC`.
  - `+0x34..+0x40`: the same edges in percent (75 / 95 / 5 / 95).
  - `+0x50` → context; context `+0x2264` → the viewport's camera.
- `0x4CD8B0(device, viewport, attributes)` points the text module at a viewport: it stores the attributes pointer in `[0x51C8E4]`. During dialogue that is `0x8C03AC`, so the letter routine `0x4CEDA0` sends every dialogue glyph to `0x4460C0` with `0x8C03AC` as its first argument. That is how the mod tells dialogue glyphs apart.
- **The viewport's camera:** horizontal field of view at `+0x64` (1.786 rad, the same as the full screen), vertical at `+0x68` (0.311 rad), screen centre at `+0x84` / `+0x88` (960 / 918 pixels). The projection scale is half the viewport's width over tan(h/2), about 697 pixels per unit here, so a glyph's screen x = centre x + x / z · (width / 2) / tan(h / 2) in camera space.

## Drawing the box
The box is drawn in `0x418590` (no arguments; called from `0x429013`; runs while `[0x4ED634]` is set):
1. `0x43EFD0(left, right, top, bottom)` with the pixel edges `[0x8C03D8]`, `[0x8C03DC]`, `[0x8C03D0]`, `[0x8C03D4]`.
2. `0x43DDD0` refreshes the copy at `0x8C03AC`; `0x4CD8B0` points the text module at it.
3. `0x445AE0(material, &out)` with the box's material `[0x4ED63C]`. It only copies material `+0x48` to `out`. The box is drawn only when `out` is non-zero.
4. `0x446500(attributes, left, right, top, bottom, material)`: a flat rectangle with float pixel edges, read straight from the globals `0x8C03D8..0x8C03D4`. It takes **six** arguments, so it can't go through the loader's four-argument detours.
5. `0x43EFD0` again with the same globals, then the text itself in `0x419090`.

A second routine, `0x418D90` (no arguments; called from `0x41B998`), draws the ordinary in-game dialogue: it walks the text slots at `0x8A4644..0x8A492C` (0x24 bytes each) and, for a slot of type 2, word-wraps its text to the box (`^` marks line breaks), then near `0x418F55`:
1. `0x43EFD0(5, 95, 75, 95)`;
2. `0x445AE0([0x4ED63C], &out)` and, when `out` is non-zero, `0x446500(0x8BE0D0, ...)` with the same globals `0x8C03D8..0x8C03D4`, drawn into viewport 1;
3. `0x43EFD0` with those globals, then the text with `0x4CDF10`.

Here `[0x51C8E4]` is `0x8BE0D0` (viewport 1), not `0x8C03AC`, so the glyphs can't be told apart by viewport. `[0x4ED634]` stays 0, so `0x418590` doesn't run.

`0x446500` itself asks `0x445AE0` again with the same material (through `0x445BC0`), so every box draw makes two calls with `[0x4ED63C]`.

Because the text is wrapped to the game's full box width before it is drawn, a long line still fills most of that width; only the box around it can shrink.

**What the mod does:** after `0x445AE0` returns for the box's material, it sets the left and right globals to the dialogue glyphs' extent from the previous frame plus `DialogueBoxPadding`, never wider than the game's edges. At the next `0x43EFD0` it puts the game's edges back (and passes them on in place of the narrowed ones), so nothing after the box sees the change. The text is the glyphs the letter routine `0x4CEDA0` draws while `0x418590` or `0x418D90` runs, counted between one box and the next, each projected through the camera of the viewport it is sent to. The second `0x445AE0` call from inside `0x446500` is ignored while the edges are narrowed. With no glyphs seen (the first frame), the box is left as the game draws it. HUD items can be drawn as text while a dialogue routine runs: the Look mode camera icon is one (at its 4:3 spot, x 326 px at 1080p, between the two lines' heights). A glyph the HUD fix moves out to the side, or holds back for a frame, is not counted. As a further guard the glyphs are grouped (each joins any other within 10 % of the box's width sideways and 30 % of its height up or down; words are under 50 px apart and lines 47 px at 1080p) and only the largest group counts as the dialogue.

It also moves the bottom edge up for short text: the glyphs' screen y (centre y `+0x88` minus y / z · the same scale; camera y is up) gives the text's top and bottom rows, and the box's bottom goes to the last row plus half the line spacing (a glyph's point is near its middle, so descenders such as p and y reach about that far below it; one-line text uses 22 % of the box's height, the spacing seen at 1080p: 47 of 217 px) plus the gap between the box's top and the first row. The top edge is never moved (the text hangs from it), the bottom never goes below the game's own, and text reaching outside the box (scrolled or cut off) keeps the game's height.

## The camera during dialogue
- While a dialogue box is open, the camera settings' aim height (set `+0x2C`, normally 1.35) reads **0**. The game's own camera stops moving (its position stays where it was when the dialogue opened), and the frame rate of the mouse reads drops to about 20 per second.
- The direct camera put its pivot at Ed + aim height, so in dialogue the pivot sat at Ed's feet, on the floor. The collision sweep (`0x43C070`) starts from the pivot, so its sphere began half inside the floor. The sweep ignores surfaces it starts inside, so the camera passed through the floor and the walls next to Ed. The sweeps themselves still ran and found other surfaces.
- **What the mod does:** below 0.5 it keeps the last good aim height (1.35 until one is seen), so the pivot stays at chest height through the dialogue (`direct_aim_height` in `modules/camera/camera.c`).
- **Other ways the sweep can return no hit** (from its disassembly, none seen in dialogue):
  - the debug no-collision byte `[0x8BD6C0]`, which an action toggles;
  - a null mechanics block (`[actor+0x14]`);
  - the camera's zone lists (mechanics block `+0x20..+0x2C`). These were unchanged in dialogue.

## Scrolling
- The dialogue scrolls through two input actions (table described in `02-camera-memory-map.md` section 8), neither shown in the Controls menu nor saved in `Current.cfg`:
  - `ScrollUp` = Or(KeyPressed 208 (down arrow), JoyOrPadPressed 0 1);
  - `ScrollDown` = Or(KeyPressed 200 (up arrow), JoyOrPadPressed 0 0).
  - The names are the other way round from the arrow keys.
- `EndDial` (closing the dialogue) already follows the jump, action and shoot actions, keyboard and pad.
- **ActionOn keyword:** `{0xF00A, 0}` then `{action pointer, 0x00FF0000}`. An action can refer to one earlier in the table: it is evaluated in table order, and `Up_Key` / `Down_Key` (entries 2 and 3) come long before the scroll actions (117 and 118).
- **What the mod does:** gives each scroll action a keyword list of its own, Or(the game's own keywords, ActionOn `Down_Key` / `Up_Key`), kept in the Controls module's state slice so it survives a hot reload. It points the action's `+4` at that list and sets the count at `+0`, from the mouse read (game thread). On shutdown it puts the game's pointer and count back. Because it uses the movement actions, rebinding forward / back in the Controls menu also moves scrolling.

## Jumping out of a dialogue
- `EndDial` = Or of ActionOn `Jump_Key`, `Jump_Pad`, `Action_Key`, `Shoot_Key`, `Shoot_Pad` and three more entries: it reads the jump key actions directly, not `Button_Jump`.
- Ed jumps on `Button_Jump` = Or(And(ActionOff `CameraAction`, ActionOn `Jump_Key`), ActionOn `Jump_Pad`); `Button_JumpOffWater` = ActionOn `Button_Jump`.
- So in a talking dialogue the press that closes it also reaches `Button_Jump`, and Ed jumps as the dialogue closes. (Other text boxes close without a jump.)
- **What the mod does** (Controls, `NoJumpOnDialogueClose`): whenever the game asks `0x445AE0` about the box's material (once or twice a frame while a box is drawn), it gives `Button_Jump` a keyword list of its own that is never on, And(ActionOn `Jump_Key`, ActionOff `Jump_Key`) (`EndDial` is unaffected). It puts the list back once no box has been drawn for 150 ms and `Jump_Key` and `Jump_Pad` are both released.
- **"IPT_fn_bIsKeyWordValid : Bad keyword"** (a fatal error, 'Input devices manager') is what the game does when an action's keyword list holds zeroes. The first version of this feature caused it through a hot reload, not through the jump: the loader starts the new core before stopping the old one, and the new Controls module cleared its state slice (new `STATE_MAGIC`) while `ScrollUp` / `ScrollDown` still used keyword lists inside it, so the old core's shutdown found nothing to put back. The module now clears the slice only at its first call after the old core has stopped.
