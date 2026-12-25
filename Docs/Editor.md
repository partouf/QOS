# An editor on QOS

Investigation and plan (2026-12-18), partly done: the build machine's vim runs
through `bin/linux`, and the terminal is an xterm ("Done" below); no native
editor yet. Which ways lead to a full-screen text
editor that runs on QOS, what each needs, and what was tried. The choices are
open. Related: `Ncurses.md` (the terminal emulator in `channels`, curses),
`Neovim.md` (the headless port), `LinuxPrograms.md` (`bin/linux`), `Ui.md`.

## Tried: BusyBox `vi` through `bin/linux` (2026-12-18)

As it was then. Since: `bin/linux` has `poll` and `ppoll`, gives files and
directories the owner's write bit (`files.cpp`; libposix's `fill_status`, for QOS's own programs,
still doesn't), and reverse video shows. BusyBox `vi` wasn't tried again.

Ubuntu's static 32-bit BusyBox (`Output/ports/busybox-i386/busybox`, 1.36.1,
which has `vi`, `less`, `more`, `ed`) on a copy of the test disk
(`Output/ports/vitest/test.img`), typed in a headless boot:
`linux /data/busybox vi /data/t.txt`.

- **It starts and draws the file**: the lines, the `~` column, the status
  line with the name and position, on the whole 160x48 picture (`TIOCGWINSZ`
  is right). Raw keys reach it (`TCSETS` → `channels::set_mode`).
- **`poll` is missing** (Linux system call 168, `linux: no system call 168`,
  written over the first line). BusyBox's `read_key` waits for every key with
  `poll`; after the first `ENOSYS` every key prints
  `vi: poll: Function not implemented` and edits go astray. `bin/linux` has
  only `pselect6` (`waiting.cpp`).
- **Every file opens `[Readonly]`**: libposix's `fill_status`
  (`Src/user/compat/posix/files/detail/file_record.cpp`) gives a regular file only read bits
  (`S_IRUSR | S_IRGRP | S_IROTH`, plus x), so `st_mode & 0222` is 0, and
  BusyBox, as most editors, takes that for a read-only file. `access(W_OK)`
  succeeds (it only checks `X_OK`). The same file would look read-only to
  every POSIX program that looks at the mode, native ones too.
- Reverse video (`CSI 7m`) is swallowed: the status line isn't highlighted.
  Harmless.

So the Linux route is two small changes away from a working `vi`: `poll`
(and `ppoll`, 309) in `bin/linux` on top of what `pselect6` does, and write
bits in `st_mode` (where the volume can be written: the USB disks and the
card reader are read-only). `less` and `more` likely need the same `poll`.

## The ways

### A. Linux programs through `bin/linux`

| | needs | gets |
|---|---|---|
| A1. BusyBox `vi` (as above) | `poll`/`ppoll`, write bits | a small vi at once; no colours, no syntax highlighting, no undo beyond BusyBox's |
| A2. other static i386 editors (nano, vim, micro, kakoune...) | a static 32-bit build: Debian/Ubuntu ship none, so built on this machine, e.g. with `zig cc -target x86-linux-musl -static` (QOS's Zig has the target, `Docs/Zig.md`) or musl-gcc, with ncurses linked in | any editor that builds static; full ncurses ones want colours and line drawing from the terminal (below) |
| A3. dynamic Linux programs (an editor from a distribution as is) | done since (`LinuxPrograms.md`, "Dynamic programs"): glibc's `ld.so` and its libraries on the data partition | everything in a distribution; a large step, not only for editors |

What A doesn't need: anything in QOS's own C library, or a port's build
system taught about QOS. What it costs: each program runs inside
`bin/linux`, and each missing Linux call shows up as an `ENOSYS` to chase.

### B. Native programs (libposix, QOS's compiler)

| | needs | gets |
|---|---|---|
| B1. a small VT100 editor in C (kilo, about 1,000 lines, or `mg` with its own terminal code) | termios raw mode, `VMIN`/`VTIME`, `TIOCGWINSZ`, `CSI H`, `K`, `J`, `?25`: all there | a native editor in an afternoon; few features |
| B2. vim | a terminal library (`tgetent`): the ncurses port (`Ncurses.md` step 3), or a stub that fails so vim falls back on its built-in `xterm`/`ansi` entries; autoconf with QOS's toolchain as `curl.sh` does; `:!` and jobs need `fork`/`exec` (libposix's `execve` is `ENOSYS`; `fork` is a copy) | the full editor; colours once `channels` shows them |
| B3. Neovim's own UI | (below) | the editor that is already ported, with Lua |
| B4. nano | ncurses (port first) | a simple, familiar editor |
| B5. QOS's own editor in C++ | the runtime's terminal access, or `ui` (`Ui.md`, a draft) | the design is entirely QOS's; the most work |

#### Neovim's UI (B3)

Since 0.10, `nvim` starts its UI as one process and the editor as a second,
`nvim --embed`, spawned through libuv (`uv_spawn`) and talking msgpack-RPC
over the child's standard input and output. On QOS:

- libuv's `qos` platform has no `uv_spawn` yet. libposix's `posix_spawn`
  takes pipe ends as the child's standard streams (`spawn.cpp`), and libuv
  already has a `posix_spawn` path (the one macOS uses): the `qos` platform
  could use that. Open: whether reading those pipes fits libuv's `poll`
  backend (readiness on a pipe to another program).
- The UI finds the terminal through its built-in terminfo (`xterm`,
  `vt100`, `linux`...) and `$TERM`; it uses colours, scroll regions,
  insert/delete line and the alternate screen when the entry says the
  terminal has them, so what `channels` interprets decides how it looks
  (below).
- With a host's Neovim instead, nothing on QOS changes: `nvim --headless
  --listen ADDRESS` on QOS, `nvim --server ADDRESS --remote-ui` on the build
  machine (`Neovim.md`). Not an editor on QOS's screen, but a check of the rest.
- Still open from `Neovim.md`: `$VIMRUNTIME` (`$HOME` is `/data/home` since
  2026-12-24, with a data partition).

## Done (2026-12-19): vim, an xterm in channels

The build machine's own vim 9.1 runs through `bin/linux` (A3, dynamic
programs, `LinuxPrograms.md`), on the console too: each terminal in
`channels` is now a grid of cells with an xterm's emulator
(`Src/modules/channels/grid.cpp`: what the `xterm` terminfo entry promises,
colours, scroll regions, insert and delete, the alternate screen, the
cursor report; host tests `tools/tests/grid_test.cpp`), `TERM=xterm` for
every environment (`userenv`), the terminfo entry in
`/data/linux/usr/share/terminfo/x/xterm`, and a terminal mode for the
output's `\n` (`MODE_NL_TO_CRNL`, termios' `OPOST`/`ONLCR`, which vim
switches off). Checked on the host: vim in a pseudo-terminal with keys as
`channels` sends them (typing, Backspace, Delete, Home, End, arrows,
`x`, `A`), its output through the grid, the screen as vim's own state.

The rest of this section is from before.

## What every full-screen editor wants from the terminal

The terminal in `channels` interpreted cursor movement, position and erase
(`escape_sequences.h`, since replaced by `grid.h`) and swallowed the rest. BusyBox `vi` and kilo get by
with that. ncurses programs (A2, B2, B4) and Neovim adapt to what the
terminfo entry promises, and look better or redraw less with more of it:

1. **Colours and attributes** (`CSI ... m`): a colour per cell. The cell
   grid holds characters only now (a `std::deque<std::string>` of lines).
2. **Scroll regions** (`CSI r`), **insert/delete line and character**
   (`CSI L`, `M`, `@`, `P`): without them ncurses and Neovim redraw whole
   screens (more output, still correct if the entry doesn't name them).
3. **The alternate screen** (`CSI ?1049 h/l`): the shell's text comes back
   after the editor quits.
4. **Line drawing** (`ESC ( 0` → CP437), for frames (nano, mc).
5. **A cursor position report** (`CSI 6n`): some programs ask for the size
   that way when `TIOCGWINSZ` fails; it doesn't here.

`Ncurses.md` (parts 1 and 4) has the plan for these. Over ssh none of this
matters: the client's terminal interprets the sequences (`sshd` passes
`TERM`), so an editor can be checked over ssh before `channels` learns them.

Also wanted by most: `$TERM` set in the console's environment (sshd sets it,
the console doesn't), and write bits in `st_mode` (above).

## What tells the ways apart

- **Soonest**: A1 (two small changes, tried) or B1.
- **The editor that is already ported**: B3, which needs `uv_spawn` and
  benefits from the terminal work.
- **Most editors for the work**: the terminal work (colours, scroll
  regions, alternate screen) plus either ncurses native (B2, B4) or static
  Linux builds (A2). The terminal work serves both, and `ftxui`, Lua and the
  text browsers (`TextBrowser.md`) too.
- **Native or Linux**: native ports become QOS programs (in `bin` or
  `data/bin`, QOS's runtime, threads); Linux ones need no port but carry
  `bin/linux`'s gaps (`LinuxPrograms.md`, "Not there yet").

## Steps (in any order the choice gives)

Done: 1 for Linux programs (the write bits for QOS's own are open), 2 (`xterm`)
and 3 (host test `tools/tests/grid_test.cpp`).

1. `bin/linux`: `poll`/`ppoll`; libposix: write bits in `st_mode`. Check:
   BusyBox `vi` edits and writes `/data/t.txt` (headless with `KEYS=`, the
   file read back with `mtype`).
2. `$TERM` for the console's programs (`vt100` or a `qos` entry).
3. The terminal in `channels`: colours, scroll regions, insert/delete, the
   alternate screen (`Ncurses.md` 1 and 4), host tests in
   `tools/tests/escape_sequences_test.cpp`.
4. The chosen editor: ncurses port + vim or nano, a static Linux build, or
   `uv_spawn` for Neovim's UI.
