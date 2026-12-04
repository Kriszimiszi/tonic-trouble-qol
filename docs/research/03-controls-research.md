# Controls research: mouse buttons in the Controls menu

Written 2026-12-04. Applies only to the English retail `TonicTrouble.exe` (SHA256 `37631F2F…`), image base `0x400000`, running with Tonic Trouble Fix 1.0.0. Heap addresses change every run; only the static addresses (`0x4…`/`0x9…`) and the offsets are stable. The reference tables (action layout, keyword codes, menu functions) are in `02-camera-memory-map.md`, section 8. This document records how they were found and why the Controls module works the way it does.

**Goal:** hold the right mouse button for Look (first person), set up the way any other control is.

**How this was found**
- **Static code:** disassembled from the running game's memory (the file on disk is encrypted) with Capstone (`dis.py`: `disp`, `imm`, `calls`, `at`, `func`).
- **Live data:** read-only scans of the running game's memory: strings, pointers to them, and the input tables they lead to.
- **Testing:** the user rebound Look in the game's Controls menu, used it in a level, and checked `TTQoL.log` and `TTQoL-controls.ini`.

Nothing was written to the game during the research.

---

## 1. First attempt: pretend the Look key is held (dropped)

**Facts**
- The game reads every input device through DirectInput `GetDeviceState`, on its device table at `0x5117E4`. There are no buffered `GetDeviceData` calls (search for `call [reg+0x28]`: none).
  - Mouse: 16-byte `DIMOUSESTATE` at `0x478F12`.
  - Keyboard: the 256-byte key array at `0x4798B7` / `0x4798CB`.
  - Joysticks: 0x50 bytes at `0x47A14D` / `0x47A162`.
- Devices of one DirectInput interface share a vtable. Here the mouse (entry 4) and entry 5 shared one, and entries 0–3 another.
- A first version hooked the keyboard read too. While the right button was down, it set the Look key's byte (Num0, DIK `0x52`) in the key array, and it hid the button from the game.

**Result:** Look worked, but only until the Look key was rebound in the Controls menu: the mod still pressed Num0. The user asked for a real binding instead of faked input. The keyboard hook was removed again.

## 2. The game's input actions

**Facts**
- The action names (`BT_Camera_Look`, `Camera_Key`, …) are heap strings. A pointer scan found exactly one reference to each, inside a table of 0x1C-byte entries. Its base and size are the globals `[0x93EDEC]` / `[0x93EDE8]` (163 actions); the code that walks it confirmed these (`0x449F70`, `0x44A1D0`, `0x44A790`).
- Each action has a list of 8-byte keywords in prefix order. The keyword codes and their names come from the exe's own name table at `0x4E03F0..0x4E044C` (code pairs) and `0x4E0260..0x4E02AC` (mouse button names: `LeftMouseButton` 3, `RightMouseButton` 4, `MiddleMouseButton` 5, `OtherMouseButton` 6). Decoded examples:

| Action | Keywords | Meaning |
|---|---|---|
| `Jump_Key` | `F006 39` | KeyPressed(Space) |
| `GamePause` | `F001 F001 F006 1D F006 2A F004 19` | Ctrl and Shift held, P just pressed |
| `Button_Jump` | `F002 F001 F00B @CameraAction F00A @Jump_Key F00A @Jump_Pad` | jump key or pad, but not while looking (prefix order: the Or's first operand is the And) |
| `MenuRightMouseButton` | `F020 4` | MousePressed(right) |
| `CameraAction` | `F002 F002 F00A @Camera_Key F00A @Camera_Pad F006 52` | Look key, Look pad button, or Num0 |
| `BT_Camera_Look` | `F001 F00B (null) F002 F00A @Camera_Key F00A @Camera_Pad` | Look key or Look pad button |

- **Look is `Camera_Key`.** The Controls menu's Look entry rebinds the one-key action `Camera_Key`, and both `BT_Camera_Look` and `CameraAction` refer to it. (`CameraAction` also has a fixed Num0, which is why Num0 still blocked jumping after Look was moved.)
- **Every one-key action the menu can change** is `{F006 KeyPressed, DIK}` (keyboard) or `{F01A JoyOrPadPressed, pad, button}` (pad).
- **The game's own menu actions** use `{F020 MousePressed, 3/4}`: the same two keywords as a key, and the input engine evaluates them in play too. So a mouse button is a binding the engine already supports; only the menu and the options file don't offer it.

## 3. The Controls menu and Current.cfg

Found by searching for code comparing against `0xF006` / `0xF01A` (`dis.py imm`): five hits, all in `0x44A1D0..0x44A9D4`.

| Address | What it does | Problem for a mouse binding |
|---|---|---|
| `0x44A240(action, mode)` | Called once a frame by the menu (`0x413106`) while it waits for a key. For `F006` it scans the bindable keys at `0x4DFCE4` for one just pressed; for `F01A` the pad buttons. Writes only the value word. Mode 1 (the menu's) swaps a clash with `0x44A1D0`. Returns 1 when bound | No mouse case; with `F020` in the action it never returns 1, so the menu would wait forever |
| `0x44A470(action)` | Name shown in the menu: looks the value up in the name table at `[0x93F20C]` (12-byte `{code, name, name}` records; key names are at most 8 characters, pad names 9) | Anything but `F006` / `F01A` returns the keyword pointer as a string (garbage) |
| `0x44A790(file)` | Writes `Current.cfg` (`GAMEDATA\OPTIONS`, encrypted): for each changeable action its name, then 2 bytes for `F006`, 4 for `F01A`, nothing otherwise | A mouse binding saves no value |
| `0x44A8D0(file)` | Reads it back: finds the action by name (`0x449F70`) and reads as many bytes as the action's **current** keyword type needs | A type mismatch shifts every later value: all bindings after it would be garbled |

Also checked:
- The menu copies the name it gets (`0x4CE9E0` is a strcpy), so the returned text only has to live until the call returns.
- When nothing was bound, the caller also ends the wait if the action at `[0x8BD2D4]` was just pressed (`0x44A6F0`). Which action that is wasn't checked.
- Every key in the name table is also bindable. So there is no spare key code an unmodded game could show for a mouse binding; a made-up code would reach that game's menu as a name lookup that fails.

## 4. Design of the Controls module

- **In play, a mouse binding is the game's own keyword pair `{F020, button}`** in the action (left 3, right 4, middle 5). Nothing is injected; the engine reads the mouse itself.
- **Left button (added later, `LeftMouse`):** the menus click through their own action `MenuLeftMouseButton` (`{F020, 3}`), which a binding leaves alone, so menu clicking is unaffected. The only clash is inside the Controls menu: if the menu starts its "press a key" wait on the same frame as the click that chose the entry, that click would become the binding. So a left click binds only once the button has been seen up at an earlier call of the same wait (a new wait = another action, or no call for 250 ms).
- **Menu (`0x44A240`):** if the action is on a mouse button, the module hands the game its earlier key for the call, so the game's code works as usual. If the game binds a key, that wins. Otherwise a right or middle click this frame binds that button, with the game's own clash handling for mode 1 (swap) and mode 2 (refuse).
- **Name (`0x44A470`):** `R Mouse` / `M Mouse` (7 characters, within the game's longest names).
- **Save and load (`0x44A790` / `0x44A8D0`):** for the call, each mouse binding is turned back into its earlier key (the *fallback*). `Current.cfg` therefore always has the layout the game expects, and still works if the mod is removed (the action is then on its old key).
- **The mouse bindings are kept in `TTQoL-controls.ini`** (`[MouseBindings]`, `Camera_Key=4,23` = right button, fallback DIK 23 = I), written whenever the game saves. After a load, each line applies only if the action still has that fallback key, so a binding changed without the mod is not overridden.
- **Hot reload:** while a core is unloaded, mouse bindings are turned into their keys, so the game's code never meets one unhandled; the next core turns them back on its first frame.

## 5. Loader: hooking game functions

- Until now the loader hooked only the DirectInput mouse and the view copy, each with its own code. The Controls module needs four game functions, so the loader got a general service (`hook_function` in `include/core_api.h`, `CORE_API_VERSION` 4):
  - It checks the function's first bytes against a signature from the core, copies the first whole instructions to a trampoline, and writes a 5-byte JMP (one atomic 8-byte compare-exchange) to one of eight thunks.
  - A thunk takes the core lock and calls the core's `core_hook(addr, args, orig)`, which offers the call to each running module. With no core loaded, or no module that wants it, the original runs.
  - Hooks stay for the whole session, so a hot-reloaded core finds them in place. New hooks therefore don't need a loader change or a game restart.
- Stolen bytes (all plain stack setup or argument loads, no relative jumps):

| Function | First bytes | Stolen |
|---|---|---|
| `0x44A240` | `sub esp,0Ch` / `mov eax,[esp+10h]` | 7 |
| `0x44A470` | `mov eax,[esp+4]` / `mov eax,[eax+4]` | 7 |
| `0x44A790` | `sub esp,8` / `push ebx` / `push esi` | 5 |
| `0x44A8D0` | `sub esp,104h` | 6 |

## 6. Test results (2026-12-04)

- **Offline:** `core_test` binds a right click on a fake action through the real hook path, reads `R Mouse` back, checks that the game's save sees the plain key and the mouse binding afterwards, and that the binding comes back after a hot reload.
- **In game:**
  - All four functions hooked at game start.
  - Choosing Look in the Controls menu and right-clicking showed `R Mouse`; holding right click in a level gave Look.
  - When the game saved its controls, `TTQoL-controls.ini` got `Camera_Key=4,23`.
- **Found later the same day:** after a hot reload that lost the module's state while the game kept the binding, the file's line was refused (`not applied (action's key is now 4)`). The module now also accepts an action that is already on that button.

## Open questions

1. Loading at the next game start (`0x44A8D0` with a mouse binding present) and the middle button have not been tried in the game yet.
2. Left button bound to an action used in play (e.g. attack): does the click that closes a menu or a dialogue also fire it once on return, as the jump key did on closing a dialogue? Untested.
3. Is `OtherMouseButton` (6) the fourth button? It would allow binding the side buttons.
4. Does a right click also do something in the menus (`MenuRightMouseButton`) that would clash while choosing a binding?
5. `BT_Camera_Look` starts with "not" of a null action pointer. Probably an action this build doesn't have; it appears to count as off.
