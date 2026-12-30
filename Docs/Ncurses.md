# ncurses on QOS: what it would take

For QOS's own programs, `Docs/Ui.md` (a text-mode UI module: windows and
widgets, no escape sequences) is the planned way instead; this document
stays the plan for ports that need curses.

The plan. Built since: an xterm in `channels` (2026-12-19, `grid.cpp`: the cell
grid, 16 colours and attributes, line drawing, scroll regions, insert and
delete, the alternate screen, UTF-8 shown with the font's CP437 glyphs), raw keys, termios,
`TERM=xterm` and the rest in `poll`; not the port itself, nor `netterm`'s
character mode. Two levels:

- **Text mode**: full-screen programs that place characters anywhere on an
  80 by 25 terminal, read single keys (arrows, function keys) without
  waiting for Enter, and redraw only what changed (ncurses' whole point).
- **Semi-graphical**: the same, plus colours, attributes (bold, reverse,
  underline as colour), and line and block drawing (boxes, frames,
  shading: ncurses' ACS characters), the Turbo Vision / `mc` / `dialog`
  look.

Both run on the existing VGA text mode, or the picture the terminals are drawn
in now (mode 3, 80x25, 16 colours, the CP437 character set, which already
holds every box and block character). A pixel framebuffer is not needed for
either (see the end).

## How the console worked when this was written (2026-12-08)

- A program's `OUT`/`ERR` go through `channels::write` into one of 8
  terminals of the module `channels`. A terminal is **a list of lines**
  (`std::deque<std::string>`, the last 500), not a grid of cells: the
  module draws the newest lines into `0xB8000` with one attribute
  (`ATTRIBUTE = 0x0700`, light grey on black). `\r` *clears* the line,
  `\b` removes a character, `\f` starts a page. There is no cursor
  addressing, no colour and no escape sequence parsing.
- `IN` is **line-based**: `channels` takes `keyboard::CHAR` events, echoes
  them and returns from `read` once Enter ends a line. `CHAR` only carries
  printable ASCII, `\n`, `\b`, `\t` and Escape; arrows, Home/End, Delete,
  F-keys and Ctrl+letter exist only as `KEY_DOWN` scan codes (with
  `EXTENDED` and the modifiers), which `channels` ignores.
- libposix (`Src/user/compat/posix/terminal.cpp`): `tcgetattr` reports
  `ICANON | ECHO`, `tcsetattr` refuses every other setting (EINVAL),
  `ioctl(TIOCGWINSZ)` says 80x25. `isatty` is true for 0..2.
- `poll`/`select` on fd 0 always say "ready" (`standard_readiness`,
  `Src/user/compat/posix/files/files.cpp`): the channel can't say whether a read would
  wait.
- `write(1, ...)` goes into the runtime's `out()` stream, **buffered by
  line**: output without a newline stays in the program until the next
  `\n`, flush or exit.
- There is no environment (`getenv("TERM")` finds nothing).
- Over the network (`netterm`): what is written to a terminal is copied
  raw to the telnet/UDP client (so escape sequences would pass through
  unchanged), but input is injected **as whole lines**, and the telnet
  side refuses every option (no `WILL ECHO`, `WILL SGA`, `DO NAWS`), so the
  client stays in line mode with local echo.

So nothing a full-screen program needs was there then; what is built since is
below; the C library side (picolibc's `termios.h`, `sys/ioctl.h`) already has
the declarations.

## What ncurses needs from the system

ncurses itself is portable C; on a new system it wants:

1. A terminal that interprets a known set of escape sequences (a terminfo
   entry describes them).
2. The terminfo entry itself: from a database on disk, or compiled into
   the library (`--with-fallbacks=NAME`, `--disable-database`).
3. `TERM` in the environment (or the program calls `newterm("qos", ...)`).
4. termios: switching off `ICANON` and `ECHO` (`raw()`, `cbreak()`,
   `noecho()`), `VMIN`/`VTIME`, and restoring the settings at `endwin()`.
5. Byte-at-a-time reads, and a way to wait for input with a timeout
   (`poll` or `select`): Escape vs. the start of an arrow key sequence
   (`ESCDELAY`), `timeout()`, `halfdelay()`, `nodelay()`.
6. `write` that reaches the screen when ncurses flushes its own buffer.
7. `TIOCGWINSZ` (there), optionally `SIGWINCH`, `SIGINT`/`SIGTSTP`
   handlers (can be configured away or left harmless).

## The work, by part

### 1. channels: a terminal emulator instead of a line list (the bulk)

Each terminal becomes a **cell grid**, 80x25 `std::uint16_t` (character +
VGA attribute), with a cursor, the current attribute, a scroll region and
a small escape sequence parser. Drawing the shown terminal is then a copy
of its grid to `0xB8000` (plus the hardware cursor). The scrollback
(Shift+PageUp) keeps working: lines that scroll off the top go into the
existing deque.

The sequences to interpret: a subset of VT100/ANSI, as the Linux console
does, enough for a terminfo entry:

| Purpose | Sequences |
|---|---|
| control characters | `\r` (column 0, *not* clear the line: a change for every program), `\n`, `\b`, `\t`, BEL |
| cursor | `CSI row;col H`, `CSI A/B/C/D`, `CSI s`/`u` or `ESC 7`/`8`, `CSI ?25 l/h` (hide/show) |
| erasing | `CSI J` (0/1/2), `CSI K` (0/1/2), `CSI n X` |
| lines and characters | `CSI L`/`M` (insert/delete lines), `CSI @`/`P` (insert/delete characters), `CSI top;bottom r` (scroll region), `ESC M` (reverse index) |
| attributes (semi-graphical) | `CSI ... m`: 0, 1 (bold = bright foreground), 5 (blink, or bright background), 7 (reverse), 22, 27, 30..37, 39, 40..47, 49, 90..97, 100..107 |
| line drawing (semi-graphical) | `ESC ( 0` / `ESC ( B` (VT100 special graphics), mapped to CP437 (`q`→0xC4, `x`→0xB3, `l`→0xDA, `k`→0xBF, `m`→0xC0, `j`→0xD9, `n`→0xC5, `t`/`u`/`v`/`w` tees, `a`→0xB1, `0`→0xDB, ...) |
| alternate screen | `CSI ?1049 h/l` (or `?47`): a second grid, so a full-screen program leaves the shell's text as it was |

Underline can't be shown in VGA text mode with the colour palette; the
terminfo entry leaves it out (ncurses then uses reverse or colour).
Sixteen background colours need blink turned off (attribute controller
register `0x10`, bit 3); otherwise 8 backgrounds and `blink` works.

Text mode needs everything except the attribute and line drawing rows;
semi-graphical needs those two more. Whichever emulator is used (below),
it is a pure part (input bytes, a grid out): in its own file in
`Src/modules/channels/` it could get host tests in `tools/tests/` like
`netstack`'s protocols.

#### Which terminal emulator

**Decided (2026-12-19): our own**, in `channels`: what the build machine's
`xterm` terminfo entry promises (`TERM=xterm`, the keys being xterm's
already), so full-screen programs such as vim work on the console.
**Built** the same day: `Src/modules/channels/grid.h` (each terminal a grid
of VGA cells, scrollback for Shift+PageUp; DECCKM switches the keys to
`ESC O x`; `MODE_NL_TO_CRNL` for `ONLCR`), host tests
`tools/tests/grid_test.cpp`.

QOS had none yet. Over telnet the client's own terminal (xterm, PuTTY,
Windows Terminal) does the work, since `netterm` passes the output
through raw; on the local screen it must be written or ported:

| Option | What it is | Fit for QOS |
|---|---|---|
| our own | only the sequences the `qos` terminfo entry lists | a few hundred lines for the VT100 subset above, no outside code, easily within a module's 128KB; UTF-8 and more colour modes would have to be written too |
| libvterm | C (MIT), used by Neovim and Emacs' vterm: bytes in, cell changes reported through callbacks | complete and well tested (UTF-8, 256 colours and true colour); some 10k lines with Unicode tables, probably fits a module but takes a good part of its 128KB |
| libtsm | C (LGPL-2.1), from the kmscon console | like libvterm; the licence is less convenient |

The terminal emulator involves **no fonts**: it only turns bytes into
cells (a character code and a colour each). In text mode the VGA card
draws those with the font in its own ROM, as it does now. A font only
comes in with a graphical framebuffer (below), and then as an existing
bitmap font that is read, never one designed for QOS.

What tells them apart: the size against a module's 128KB, whether UTF-8
(`ncursesw`) or xterm-level compatibility is wanted, the licence, and
outside code against code to write and maintain. Whichever is used,
replacing it later only changes what is behind the grid, not the exports
or libposix.

Terminal 0 also gets QKernel's own lines (interleaved with anything a
full-screen program draws there) and goes to the serial port: a
full-screen program there would be drawn over by them; on a terminal of
its own (`startup`'s `{.terminal = N}`, as for Lua) it isn't.

### 2. channels: raw keyboard input

- **Per-terminal modes**: canonical/echo on or off, set through a new
  export (e.g. `channels::set_mode(channel, flags)`, open to programs) that
  libposix's `tcsetattr` calls. In raw mode `read` returns what has been
  typed (at least one byte), without echo and without waiting for Enter.
- **Keys as bytes**: in raw mode, translate `KEY_DOWN` events into what an
  xterm/Linux console sends: arrows `ESC [ A..D`, Home/End `ESC [ H`/`F`
  (or `1~`/`4~`), Insert/Delete `ESC [ 2~`/`3~`, PageUp/PageDown
  `ESC [ 5~`/`6~`, F1..F4 `ESC O P..S`, F5..F12 `ESC [ 15~`.., Ctrl+letter
  as 1..26 (so Ctrl+C reaches the program as `\x03` unless `ISIG` is
  handled). The terminfo entry then lists the same `kcuu1`, `kf1`, ...
  Alt+F1..F8 and Shift+PageUp/PageDown stay with QKernel (terminal switch,
  scrollback).
- **Not waiting**: an export that says how many bytes are ready
  (`channels::available(IN)`), and a `read` that can return 0 at once or
  wait with a time limit, for `VMIN`/`VTIME`; `standard_readiness` then
  answers truthfully, and `poll`/`select` with a timeout work on fd 0.

#### The key sequences (decided 2026-12-08)

The keyboard sends what an **xterm** sends: telnet clients (PuTTY,
Windows Terminal, xterm) send exactly those, so a program gets the same
bytes from the local keyboard and over `netterm`, and the `qos` terminfo
entry describes xterm's keys. In raw mode `channels` puts a key's whole
sequence into the terminal's input at once, so a reader sees it complete;
the Escape key alone stays a lone `ESC`.

| Key | Bytes |
|---|---|
| letters, digits, punctuation | the character (as `CHAR` events have it now) |
| Enter, keypad Enter | `\r` (termios' `ICRNL` makes it `\n` when set) |
| Backspace | `0x7F` (DEL: xterm's and Linux's `VERASE`) |
| Tab, Shift+Tab | `\t`, `ESC [ Z` |
| Escape | `ESC` |
| arrows | `ESC [ A` / `B` / `C` / `D` |
| Home, End | `ESC [ H`, `ESC [ F` |
| Insert, Delete | `ESC [ 2~`, `ESC [ 3~` |
| PageUp, PageDown | `ESC [ 5~`, `ESC [ 6~` |
| F1..F4 | `ESC O P` .. `ESC O S` |
| F5..F12 | `ESC [ 15~`, `17~`, `18~`, `19~`, `20~`, `21~`, `23~`, `24~` (xterm's gaps) |
| Ctrl+letter | 1..26 (Ctrl+C is `0x03`: without signals, a byte for the program) |
| Ctrl+`[`, `\`, `]` | 27, 28, 29 |
| Alt+key | `ESC`, then the key |
| modifiers on special keys | xterm's `ESC [ 1 ; m X`, m = 1 + Shift 1 + Alt 2 + Ctrl 4 (Ctrl+Right `ESC [ 1;5C`, Shift+F5 `ESC [ 15;2~`) |

Two modes the output side switches (the parser of part 1 sets them per
terminal, the translation reads them):

- **DECCKM** (`CSI ?1h`/`l`, application cursor keys): arrows, Home and
  End then send `ESC O A`, `ESC O H`, ... ncurses switches it on with
  `keypad()` (terminfo `smkx`).
- **DECKPAM/DECKPNM** (`ESC =`/`ESC >`, application keypad): accepted and
  ignored at first; the keypad sends navigation keys, since QKernel
  doesn't track NumLock.

Alt+F1..F8 (terminals) and Shift+PageUp/PageDown (scrollback) never
reach a program. Without `ISIG`, Ctrl+C, Ctrl+Z and Ctrl+\ are bytes.
Only the US layout (QKernel's tables; another layout changes the
character table, not the sequences) and codes below 128 (enough for
xterm's sequences and 8-bit ncurses; UTF-8 input comes with the
emulator's UTF-8).

Built (2026-12-08): QKernel's driver publishes logical key
codes (USB HID usages, `keyboard::key`) instead of PS/2 scan codes, and
the table above is `Src/modules/channels/key_sequences.cpp` (pure, host
test `key_sequences`, 56 checks); raw mode calls it.

Raw mode built too (2026-12-08): `channels::set_mode`/`mode`/`available`/
`read_within`, libposix's `tcsetattr`/`tcgetattr` (`ICANON`, `ECHO`,
`ICRNL`, `VMIN`/`VTIME`), `read` and `poll` on standard input;
`data/test/keytest` (plain termios, `poll`, `read`) printed every row of the
table above. DECCKM came with the emulator (`grid.cpp`); netterm's
character mode (part 5) for its telnet options.

#### Where the code goes

- **It runs in `channels`, in ring 0.** The keys for a terminal arrive
  there (it knows which terminal is shown and owns its input queue),
  `netterm` injects there, and the modes, echo, `available` and the timed
  read belong to that input queue; the output parser must be there
  anyway, since only ring 0 writes `0xB8000`. A library in the program
  would have to read the keyboard events and know the shown terminal
  itself, and local and remote input would take different paths.
- **It lives in pure files** with their own namespace and no QOS
  dependencies, as `netstack`'s protocols: `key_sequences.h/.cpp` (a key,
  its modifiers and the terminal's modes in, bytes out) and later the
  output parser, in `Src/modules/channels/`, compiled into the module and
  for the host in `tools/tests/` (with the sanitizers). The same files
  could serve a program-side library later (a PDCurses backend).
- **A module of its own later, if needed**: `terminals` (grid, parser,
  keys, modes) with `channels` left to route streams, when `channels`
  grows toward its 128KB (libvterm). The exports programs see stay the
  same.
- **Libraries for programs** are only the program side: ncurses
  (`lib/libncurses.so`) and the termios calls in libposix, which forward
  to `channels`' exports.

### 3. libposix and the runtime

- `tcsetattr`: accept `ICANON`, `ECHO`, `ISIG`, `VMIN`, `VTIME` and pass
  them on (other flags taken and ignored, as most ports expect);
  `tcgetattr` reports the current ones.
- `write` to fd 1/2: flush the stream after each call (or make a terminal
  stream unbuffered while not canonical), so an ncurses refresh shows up
  at once.
- An environment with at least `TERM` (`environ` for picolibc's
  `getenv`): there, `TERM=xterm` (`userenv`), so the port's entry can be
  `xterm` where this plan says `qos`.
- `signal`/`sigaction`: whatever ncurses' configure finds must link; no
  signal ever arrives, which is harmless (no `SIGWINCH`: the size is
  fixed).

### 4. The port itself: `ports/ncurses.sh`

ncurses uses autoconf, so it needs `port_build_custom` (the ports library
already supports that, `ports.sh`) running `configure` with the
QOS toolchain: roughly

    --host=i686-elf --without-cxx --without-ada --without-progs
    --without-tests --without-manpages --disable-database
    --with-fallbacks=qos --disable-widec / --enable-widec --without-dlsym
    --with-shared (lib/libncurses.so) --disable-termcap

- **terminfo**: the disk can't hold a terminfo tree comfortably (one
  level of directories, 12-character names), so the entry is compiled in
  (`--with-fallbacks=qos`, which needs the entry, `ports/ncurses/qos.ti`,
  compiled by the host's `tic` during the build). The nearest existing
  entries are `linux` and `vt100`/`xterm`, depending on what the emulator
  does.
- **Narrow or wide**: `ncurses` (8-bit) with ACS through `ESC ( 0` works
  on the VGA screen and unchanged over telnet (the remote terminal knows
  VT100 line drawing). `ncursesw` (UTF-8) needs picolibc's multibyte
  support switched on and UTF-8 in the emulator (libvterm has it; our own
  would need a decoder), mapped to CP437 in text mode, or drawn with a
  Unicode font in a graphical mode; some programs only build against
  `ncursesw`.
- A small test program (`test/curstest`: a box, colours, arrow keys,
  `getch` with a timeout) under `TEST_PROGRAMS`.

### 5. netterm (for full-screen programs over telnet)

- Telnet negotiation: `WILL ECHO` and `WILL SUPPRESS-GO-AHEAD` (the client
  goes to character mode), optionally `DO NAWS` (window size) and
  `DO TERMINAL-TYPE`.
- Character-at-a-time input: a raw `inject` (bytes, not lines) when the
  terminal is in raw mode; `\r\0` / `\r\n` from the client as `\r`.
- Output needs nothing: the raw copy already carries the escape sequences.
  The remote terminal should be at least 80x25 (`NAWS` could tell the
  program, but the local grid stays 80x25).

## Alternative: PDCurses with a QOS backend

PDCurses has a small platform layer (`pdcdisp.c`, `pdckbd.c`,
`pdcscrn.c`, `pdcutil.c`, a few hundred lines; its DOS port writes video
memory directly). A QOS backend would write a program's own cell buffer
through a new `channels` export and read `keyboard` events directly: no
terminfo, no escape sequences, colours and CP437 for free. But it only
works on the local screen (not over `netterm`), and programs written for
ncurses (with terminfo calls) don't all build against it. The terminal
emulator (part 1) is useful for every program (Lua's line editing, a
future shell, `less`) and over `netterm`; PDCurses needs less work if
only local curses programs matter.

## Since this was written (checked against the code, 2026-12-08)

 Three things have changed around it, and they shape the work:

- **Shared cores** (`Docs/Cooperative.md`): several programs can take turns
  on one core, cooperatively. Every wait must therefore give the core away
  (`uptime::nap` in a module, the system call `YIELD` with a time in a
  program). A raw-mode `read` that waits, a timed read (`VMIN`/`VTIME`)
  and `channels::available` polling must all rest that way, as
  `read_typed` already does; a full-screen program that spins on its
  input would stop every other program on its core.
- **`poll`/`select` spun** (`Src/user/compat/posix/readiness.cpp`): the
  waiting loop asks the descriptors again and again with no rest in between,
  so a program waiting in `poll` takes its whole core (on a shared core: stops
  the others). Not ncurses' problem only: every socket program waits there
  (curl). It needs a rest between rounds (`YIELD` with a time, as `nanosleep`
  does), whatever else changes. *Done* (2026-12-08): 200 µs between rounds
  (`Docs/PosixSockets.md`).
- **Form feed**: `channels` takes `\f` as "a new page" (every line gone),
  (`bin/tasklist` redrew itself with it until it became a one-shot list,
  as ps; `bin/ftasklist` is the one that redraws). With a cell grid, `\f`
  can stay that (clear and home) or a program can switch to `CSI 2J` /
  `CSI H`.
- **A cursor and the first escape sequences** (2026-12-08, for FTXUI's
  in-place redraw, `bin/ftasklist`): no separate cell grid; the lines a
  terminal keeps are its rows, with a cursor that `CSI A/B/C/D`, `CSI H`
  move among the lines on the screen, `CSI K`/`CSI J` erasing, `CSI ?25
  l/h` hiding and showing the cursor; text
  written there replaces what was. `\r` now goes to column 0 instead of
  clearing the line. Colours (`CSI m`) and private modes are swallowed,
  not shown yet. Part 1 above is that much smaller now: what remains is
  the attributes (a colour per character), line drawing, scroll regions,
  insert/delete, and the alternate screen (all built 2026-12-19, above).

## Supporting work worth doing before ncurses

Each of these is useful on its own (for Lua, `tasklist`, a shell, programs
over the network), small to medium, and a step toward ncurses without
committing to it. Built: 1, 2 and 4, and of 3 all but the line editing and
`tasklist`'s keys; not 5:

1. **Rest in `poll`/`select`** (libposix): a rest between rounds. Small;
   fixes a real problem today.
2. **The cell grid and a VT100-subset parser in `channels`** (part 1, text
   rows only), as a pure part with host tests; `\r` to column 0. Programs
   that print lines see no difference; `tasklist` can then redraw in
   place and in colour.
3. **Keys as bytes and per-terminal modes** (part 2): raw/echo modes as an
   export, `KEY_DOWN` translated to escape sequences, `available` and a
   timed read that rest. Lets programs read single keys: `tasklist`
   could sort or quit on a key, Lua could get line editing.
4. **termios and the runtime** (part 3): `tcsetattr` passing modes on,
   flushing `write` to a terminal, `TERM` in an environment. Small once 3
   exists.
5. **netterm character mode** (part 5): `WILL ECHO`, `WILL SGA`, raw
   `inject`. Small once 3 exists; makes the telnet Lua behave like the
   local one.

The ncurses port itself (part 4) and colours/line drawing (step 4 below)
come after, when a program needs them.

## What depends on what, and rough size

Built: 1, 2 and 4 (as an xterm, not a `qos` entry); not 3 and 5.

1. Grid + emulator in `channels` (text sequences), host tests; `\r` to
   column 0 (the only change existing programs would see).
2. Raw mode, key sequences, `available`/timed read; libposix `tcsetattr`,
   `poll` on fd 0, flushing `write`, `TERM`. Testable without ncurses (a
   program moving a cursor).
3. `ports/ncurses.sh` with the `qos` terminfo entry; a test program.
   Needs 1 and 2; with these three, text mode works.
4. SGR colours/attributes, VT100 line drawing → CP437, blink bit, the
   alternate screen; the terminfo entry grows (`colors#8` or `#16`,
   `pairs#64`, `setaf`/`setab`, `acsc`, `smacs`/`rmacs`, `smcup`/`rmcup`).
   Needs 1; with it, semi-graphical works.
5. netterm: telnet options and raw input. Needs 2's raw mode.

1 and 2 are most of the work (less of 1 with a ported emulator); 3 is
mostly build plumbing; 4 is small once 1 exists.

## Beyond: a graphical (framebuffer) console

If "semi-graphical" should mean more than VGA text can show (Unicode glyphs,
real underline and italics, 256 colours; more rows and columns alone don't
need it), the terminal emulator's grid would be drawn with a bitmap font into
a linear framebuffer instead of `0xB8000`. Built since for the E-350 and QEMU
(`Docs/Graphics.md`), with the VGA's own font; Unicode glyphs and more colours
are still open. ncurses wouldn't change (only the terminfo entry's size and
colours); it's a separate project on top of step 1.

### The font

No font library is needed, and no font is made for QOS: ncurses only
sends escape sequences, the terminal emulator only fills cells, and the
code that puts the grid into the framebuffer draws each cell from an
existing bitmap font, an array with one bit per pixel (8x16: 16 bytes a
character). Drawing a cell is copying its glyph's bits as foreground or
background pixels, some 30 lines.

| Source | Size | Characters | Notes |
|---|---|---|---|
| the VGA card's own font | 4KB (256 x 8x16) | CP437 only, as text mode now | the same glyphs as text mode, so in a graphical mode it only gives more rows and columns, which text mode gets itself (80x50 with the 8x8 font, 90x60 by reprogramming the CRTC); usable while another font isn't loaded yet |
| a PSF2 font (the Linux console's format, e.g. Terminus, SIL OFL) | 4..40KB | 256 or 512, with a table from Unicode to glyphs | a short header and the bitmaps; compiled into `channels` or read from a file; Terminus also comes in larger sizes (up to 16x32) for high resolutions |
| GNU Unifont | about 2MB | nearly all of Unicode | only with UTF-8 (`ncursesw`); too big for a module (128KB), so a file read into the kernel heap; fits the 32MB disk, but a lot for a console |
| TrueType through FreeType (a port) | a large library | scalable, anti-aliased | not needed for a terminal (every cell is the same size) |

What the choice of font decides: a PSF2 font with a Unicode table
(Terminus, 8x16 up to 16x32 depending on the resolution) goes with UTF-8
in the terminal emulator and `ncursesw`; Unifont covers what such a font
lacks, at its size. The graphical mode is only worth it for what text
mode can't do (Unicode glyphs, real underline and italics, 256 and true
colours, any size); more rows and columns alone a text mode with more
lines gives without a framebuffer.
