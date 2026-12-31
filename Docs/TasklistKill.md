# Ending a program from ftasklist

Built (2026-12-31): in `bin/ftasklist` the arrows, PageUp, PageDown, Home and End choose a program, F9 or `k` ends it with
everything it started, after a question (`y`, or `n`/Esc). The list scrolls, so every program can be reached.

**The user's choice (2026-12-31): where `ftasklist` may not end the program itself, `sudo` asks for the passphrase on the
terminal**, and the list comes back. Not chosen: only saying why, and letting users end their own programs without a
passphrase (a rule in QKernel, or a request to `sudod`).

## Who may end what

`may_end`, `Src/cpp/kernel/programs/detail/program_table.cpp`. One of:

1. the asking program started it, or started a program it descends from;
2. the asking program has clearance 0 to 2, and the other one the same clearance or a less privileged one.

The user (uid) isn't looked at. Rule 1 is about the asking program itself, `kill` or `ftasklist`, not the shell. So at
clearance 3 to 9 both are refused for nearly every program, and `sudo` is needed.

`END` ends the program and every running program started from it, copies (`fork`) too, with exit code 137.

## How it works

- **`ending.cpp`** asks QKernel (`END`) first. Refused: the terminal is cleared, its modes put back, and
  `sbin/sudo kill NUMBER` started on it, without `-c` (the most the key may grant). `ftasklist` reads no keys until it ended, so
  the passphrase only ever reaches `sudo`. When it didn't work, `sudo`'s reason stays until a key is pressed.
- **`sudod`** does the ending, and refuses a program more privileged than the key grants: `sbin/update` (clearance 1)
  can't be ended this way.
- **`keys.cpp`** makes keys of the terminal's bytes, also when a sequence comes in pieces; Esc counts when nothing followed it at
  the next look (0.1 s).
- **The page** is drawn from a sample taken every SECONDS; a key redraws from the same sample, so CPU % doesn't jump. The
  chosen program is kept by its number, so it stays chosen when the list moves; one that is gone gives its place to the
  nearest. Threads' rows can't be chosen.
- `ftasklist` and the shell above it can be ended as any other; the question says "(ftasklist too)".

Tests: `tools/tests/run.sh ftasklist_keys`; in QEMU with a user of clearance 5: a shell with its child on another terminal,
`ftasklist` itself, a wrong passphrase and Ctrl+C, `sbin/update` refused, a text screen of 25 rows.
