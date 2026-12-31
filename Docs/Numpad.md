# The numeric keypad

Built (2026-12-31): the keypad types digits, `.`, `/ * - +` and Enter at login, in the shell and in every
program that reads a terminal; with Num Lock off its keys are Home, End, the arrows, PageUp, PageDown, Insert and Delete.

**The user's choice (2026-12-31): each terminal has a Num Lock of its own, on at the start.** The key switches that of
the terminal shown; the keyboards' light shows the state of the terminal shown.

## How it works

| Part | What it does |
|---|---|
| QKernel (`Src/cpp/kernel/devices/keyboard.cpp`) | publishes the keypad's keys as keys, as before: it knows no Num Lock. A `CHAR` only for `*`. It keeps which lights are on (`keyboard::set_lights`, `keyboard::lights`, modules only) and sends them to the PS/2 keyboard |
| `channels` (`input.cpp`, `key_sequences.cpp`) | the state of each terminal, also while nobody reads it; `keypad_character` makes the character, in line mode and in raw mode. Its background function sets the lights for the terminal shown |
| `usb` (`devices/lights.cpp`) | gives its keyboards the lights when they changed (`SET_REPORT`, in the boot processor's loop, where it may wait) |
| `sbin/wayland` | asks its terminal's state at the start (`channels::is_num_lock_on`), then follows the key; clients get it as a locked modifier (Mod2) |

- **Shift** with Num Lock on: the key navigates, as in the keymap the Wayland server sends, and the program sees Home, not
  Shift+Home. With Num Lock off it is Shift+Home.
- **PS/2:** the light takes two bytes (`0xED`, then the lights), each answered with `0xFA`, or `0xFE` for "again". The interrupt
  takes the answers and sends the second byte; nothing waits. After three tries without success it stops until the
  lights change again.
- **USB:** a keyboard that refuses the request once isn't asked again.
- **Remote terminals** (SSH, `netterm`): the client's own keyboard and Num Lock decide.

Tests: `tools/tests/run.sh key_sequences wayland_server`; in QEMU `data/test/keytest` prints a key's bytes, and QEMU's
VNC server tells the light of the PS/2 and the USB keyboard.

## Not done, to choose

- **Programs that read the topic `keyboard` themselves** see keys, no characters, for the keypad (`bin/typing`). `bin/linux` with
  key codes passes them on, and the program keeps its own Num Lock; asking for the state or the light (`KDGKBLED`, `KDGETLED`, ...)
  gives `ENOTTY`. In NetSurf the keypad is the mouse.
- **Application keypad mode** (`ESC =`, `ESC >`) is ignored: digits are digits in every program. As xterm it would only
  count while the keypad navigates; always, as a VT100, digits would be no digits in programs that don't expect it.
- **Caps Lock** does nothing yet. It could be kept in the same places; `keyboard::CAPS_LOCK_LIGHT` is there.
