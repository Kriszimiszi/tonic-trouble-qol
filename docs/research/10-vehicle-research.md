# Vehicle research: the flying platform Ed steers with his pogo stick

Written 2026-12-04. Applies only to the English retail `TonicTrouble.exe` (SHA256 `37631F2F…`) with Tonic Trouble Fix 1.0.0. Heap addresses change every run; only offsets and static addresses are stable. Found with read-only recordings while the user steered, plus three write tests (restored afterwards).

## How the game steers it
- Each press of left / right starts a turn about **0.55 s** after the key goes down. The platform then turns at a fixed **80°/s** (1.3963 rad/s).
- Holding the key keeps it turning. After the key is let go, the turn always runs on to a whole step of about 27–30°, so a tap is always one step.
- The platform's script turns on `Button_Left` / `Button_Right`. With their keyword pointers set to NULL, the keys did nothing to it.

## Finding it
- Ed rides as a child: `[Ed + 0x1C]` is a type-0xB superobject (a part of the platform), and its parent is the platform's actor superobject (type 4).
- The actor's instance name is in its standard-game block, `[[so + 4] + 4] + 0x48`: `IVP_Plate_forme_nourrie1` (model `leg_PFnouri`). Ed's own reads `Ed`.

## Its heading and matrices
- Its dynamics block `[[so + 4] + 8]` keeps 0x1C-byte pose records `{x, y, z, heading, ?, ?, 1.0}` at `+0x178`, `+0x39C` and `+0x3B8`, so the heading is at `+0x184`, `+0x3A8` (one frame older while turning) and `+0x3C4`. During a turn `+0x370` / `+0x38C` hold the turn speed (1.396) and `+0x37C` / `+0x398` the direction (±1).
- Writing the heading copies alone changes nothing on screen: the game does not rebuild the matrices from them while the platform isn't turning.
- Rotating its local and global matrices (both 3×3 copies) sticks. But the game's next turn rebuilds them from the heading, which undid that rotation.
- So the mod writes both, keeping them consistent.

## Ed on the platform
- Ed's own pose does not follow the platform's rotation. His matrices are rebuilt every frame from his dynamics: pose records `{x, y, z, heading}` at `+0x178`, `+0x39C` and `+0x3B8`, in world coordinates. With only the platform turned (first version of the module), he kept facing the same way and slid off his place on it. So the module turns his pose records about the platform's origin by the same angle.
- Hiding the keys from the game also stopped Ed's steering animations. The module therefore lets the game see them (`GameAnimations=1`) and each frame takes back whatever the game turned the platform since the last frame. - The game does not turn Ed by the same angle as the platform: with the game's turn taken back by the same angle for both, Ed ended up a little further round to that side after every press, and the offset added up. So the module now holds Ed at his place on the platform instead: his position in the platform's frame and his heading relative to it. They are taken from the game until the first left / right of a steering session, then held.
- His place while steering, from a recording before the mod steered: Ed's local matrix (relative to the platform part, which sits at `(0, 1.03, -1.36)` turned -90°) is at `(-0.02, -0.42, 1.45)`, turned +89.9°. So he faces the platform's forward direction, at about `(-0.42, 1.05)` in the platform's frame.

## When Ed steers
- He stays parented to the platform with the pogo out too, and then walks around on it with the same keys. So "Ed is on the platform" is not enough.
- His current animation state is `[[[Ed + 4] + 0] + 4]`. States are linked by `+0`, and `[state + 8]` is the family's list header (`+0` first, `+8` count; Ed's family has 369). While steering the state was always one of index **188–196**; with the pogo out it was 0, 10, 158 or 159.
- No flag in the first 0x200 bytes of the blocks Ed's actor points to told the two apart.

## Open questions
- Does the platform fly where it faces after a turn made by the mod? In one recording it moved about 12° off its facing just after a game turn, so its velocity may follow the heading with some lag.
- Are there other platforms or levels that use the same steering, and do states 188–196 cover the pogo insert / remove animations?
