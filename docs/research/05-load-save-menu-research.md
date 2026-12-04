# Load Save screen research: scroll arrows around the save name

Written 2026-12-04. Applies only to the English retail `TonicTrouble.exe` (SHA256 `37631F2F…`), image base `0x400000`, running with Tonic Trouble Fix 1.0.0. Heap addresses change every run; only the static addresses (`0x4…`/`0x8…`/`0x9…`) and the offsets are stable. Used by the Menu module (`modules/menu/menu.c`).

## Method
- **Live data:** with the game on the Load Save screen, a read-only string scan for the two save names, then a pointer scan for the list entries and the text buffer that hold them.
- **Code:** disassembly of the live process (the exe on disk is encrypted) around every static address found.

## Findings
- **Save list:** a linked list whose header is pointed to by `[0x8C26D0]`. Each entry: `+0` next, `+4` previous, `+0xC` → the save's name.
- **Save on screen:** `[0x8F4388]` → the list entry currently shown.
- **Current player name:** a static copy at `0x8F420A`. `0x40F710(name)` copies a name into it; it is what the game writes to the options file and uses for loading. It is not the text on screen.
- **Screen procedures** (cdecl; the first argument is the name's text object):

| Address | What it does |
|---|---|
| `0x432890` | Shows the current player's save (the first one if there is no match) |
| `0x432940` | Right: next entry, wrapping round to the first |
| `0x4329D0` | Left: previous entry, wrapping round |

  Each sets `[0x8F4388]`, passes the entry's name to the set-text routine, calls `0x40F710` with it, and then does more menu work.
- **Set text `0x44DBB0(text object, string)`:** used by many menus. It only acts if flag `0x200` is set in the object's `+4`. `[[object]]` is a text handle. `0x4CE9E0(handle, string)` copies the string into that text's buffer (a plain strcpy, no length check), and `0x4CEA20(handle)` lays the letters out again.
- **Text table:** `[[0x51C8F0] + handle*4]` is the text's struct (`0x4CE970` looks it up). It begins with pointers to the buffer and to the per-letter data stored right after it; the gap between them is the buffer size plus its terminating zero.
- **The name's text buffer** holds 15 characters (16 bytes here). A longer string would overwrite the per-letter data, so the module checks the room first.

## Letters, colours and wobble
- **Menu letters are small 3D models,** one per character, placed each frame from the text buffer.
- **The font has no `<`:** it draws a `>` for it. The font does have `(` `)` `[` `]` `{` `}`, and in game `(` and `)` look like left and right arrows. It has no `«` `»` `‹` `›`, but it does have `/` `\` `-`.
- **Per-letter data,** from the text struct:
  - `+4` → one record per letter (0xE8 bytes). It starts with a matrix block, laid out like the camera's: rotation `+0x10`, scale `+0x34`. The game rebuilds that block every frame.
  - At record `+0xB8` there is a wobble spring for each axis, as `{scale, speed, limit, 0}`. The selected item's letters run with limit `FLT_MAX`. A still letter, like the screen titles, has `{1, 0, 0, 0}`, and a letter written to that stays still until it is restyled.
  - `+0x14` → each letter's material. A write there stays until the text is restyled.
- **Letter styles** are 0x24 bytes and stored statically, with the material at `+0x20`:

| Address | Style | Wobble params (`+0x14`) |
|---|---|---|
| `0x51C840` | Unselected item (yellow) | `23 41 0A 1E` |
| `0x51C864` | Unselected item, another material | `23 41 0A 1E` |
| `0x51C888` | Selected item (red) | `23 41 0A 1E` |
| `0x51C8AC` | Plain | none |

- **Applying a style:** `0x4CC020(handle, style, letter)` applies one to a single letter. The material setters are `0x4CD5D0` (whole text) and `0x4CD620` (one letter). The menu restyles the whole text when its selection changes.

## How the Menu module uses it
- It detours the three screen procedures, and the set-text routine.
- While one of the procedures runs, a set-text call whose string is the shown entry's name gets `( NAME )` instead. If that doesn't fit it gets `(NAME)`, and if neither fits it gets the plain name.
- Once a frame, while the box still shows that text, the name's letters get a still wobble spring, and the first and last letters get the unselected style's material. Each arrow keeps its wobble, or gets back the wobble its neighbour had before it was stilled.
- The list, the chosen entry and `0x8F420A` are untouched, so loading works as before.
