# Graphics video modes

Plan, partly built (the terminals in a picture, the module `display`): QOS on
a pixel framebuffer instead of (or as well as) VGA text mode at `0xB8000`. It
lists what has to change, the options for each part and what each costs; the
choices are open (end of the document). Related: `Ncurses.md` ("Beyond: a
graphical console", the fonts), `Ui.md` (its framebuffer backend), `Usb.md`
part 2 (the G19's LCD, a second display).

## What exists now

- Until the module `startup` runs, everything on the screen is VGA text mode 3
  (80x25, 16 colours, CP437), written to `0xB8000`: stage 2 and QKernel
  through `qos/vga.h` (`Src/cpp/common/vga.cpp`, shared, no lock of its own;
  `qos::screen::Line` in QKernel), and after the modules are in, the module
  `channels` (`Src/modules/channels/screen.cpp`: it composes a page and draws
  only the cells that differ, as VGA text or in a picture: below). QKernel's
  halt lines (exceptions) write `0xB8000` again themselves.
- `BootInfo` hands over `vga_cursor` and `vga_attr`; it has a `size`
  field for larger versions.
- Only stage 2 calls the BIOS (`bios_interrupt`, back to real mode for
  INT 13h / 15h). QKernel never returns to real mode; it is paged from
  `paging::init` on.
- Device memory for modules is mapped uncached (`PCD | PWT`) into a 32MB
  window (`qos/kernel/device_memory.h`). Write-combining through the
  PAT is there since 2026-12-16 (`memory::map_combining`).
- Stage 2 had about 430 bytes left of its 11 sectors when this was written (5197 of 5632);
  stage 1 about 76.
- COM1 (`serial.log`) copies everything from stage 2 on; it is
  independent of the screen and keeps working whatever the mode.

The machines:

| | Display | BIOS video | Notes |
|---|---|---|---|
| QEMU (`run.sh`, default `-vga std`) | PCI `1234:1111`, Bochs VBE (`VBE_DISPI` ports `0x1CE`/`0x1CF`), framebuffer at BAR 0 | SeaVGABIOS with VBE 2.0+ and a linear framebuffer, modes up to 2560x1600x32 | `--headless` screenshots show either mode |
| Bochs | the same Bochs VBE | LGPL VGABIOS with VBE | |
| E-350 | AMD Radeon HD 6310 (Wrestler, `1002:9802`, `00:01.0`), Video ROM at `0xC0000` | AMI CSM with the card's own VBE ROM | booted the legacy way (CSM); its BIOS boots USB sticks only through UEFI (GOP there, not used by QOS) |

## The terminals in a picture: built

Since 2026-12-16 the terminals can be drawn in a picture instead of VGA text:
on the E-350 160 columns by 48 rows (1280x768), in QEMU any size.
`etc/display.conf` (`Src/display.conf`) says whether from the boot on: the
module `startup` sets it up before it starts the programs (`display.cpp`);
without a card that can, it stays VGA text.

- **The card's module gives the picture** (`channels::use_picture`: address,
  size, pitch): `radeon::text_on` in the mode the firmware left
  (`Radeon.md`), `bochsvga::text_on(width, height)` for QEMU's and Bochs's
  card (option E below). `text_off` goes back. Clearances 0 to 2, so through
  `probed`.
- **`channels` draws in it** (`canvas.cpp`), with the VGA's own font, read
  once from its memory while it still is in text mode (`font.cpp`). Its screen
  is a grid of cells in memory; only those that changed are drawn, from the
  boot processor's loop, so much output costs only a few redraws per tick.
- **When QKernel halts** (an exception of its own) it calls
  `channels::leave_picture`: the card's module brings VGA text back, where
  the red line appears.

Programs get the size from `channels::size`, or `TIOCGWINSZ` (libposix, and
`bin/linux` for Linux programs).

Not there yet: telling a program that the size changed; more colours; scrolling by the GPU.

## The parts

1. Setting a mode (who talks to the hardware, and when).
2. Handing it over (`BootInfo`) and mapping it (caching).
3. Drawing text into it: the boot output, the halt lines, the terminals.
4. Choosing the mode, and a way back to text mode when it goes wrong.
5. Programs: whether and how they draw pixels.

### 1. Setting a mode

| Option | Where | Mode changes after boot | QEMU / Bochs | E-350 | Cost |
|---|---|---|---|---|---|
| **A. VBE in stage 2** | `INT 10h AX=4F00h/4F01h/4F02h` through `bios_interrupt`, at the end of `stage2_main` (after the last print, like E820) | no | yes | yes (the card's VBE ROM in the CSM) | little code, but stage 2 has ~430 bytes: the mode list walk and the info buffers likely need room made (see below) |
| **B. VBE from QKernel, early** | `kernel_main` before `paging::init` (or with paging off briefly: the low 4MB is 1:1), through a real-mode thunk copied below 1MB, as the AP trampoline is to `0x8000`; QKernel's GDT needs 16-bit selectors for it (`0x28` is user data there now) | only at boot, before the APs and the APIC | yes | yes | no size limit; QKernel's IDT/PIC/GDT state has to be restored after each call, as stage 2 does |
| **C. VBE at run time through virtual 8086 mode** | a v8086 task with a monitor in QKernel (emulates `CLI`/`STI`/`INT`/`IN`/`OUT`, IOPL), the low 1MB mapped 1:1 (it is) | yes | yes | likely; some video ROMs use 32-bit instructions or call the PCI BIOS, which the monitor must allow | a monitor in the kernel (some hundred lines), a new kind of task, interrupts from the ROM to route |
| **D. VBE at run time through an x86 emulator** | the video ROM interpreted in software in a module (x86emu, as Xorg, coreboot and U-Boot used; MIT-licensed C) with callbacks for I/O ports and memory | yes, from any core and any state | yes | yes (that is what x86emu was made for) | a port of some thousands of lines; the module limit (128KB) may be tight; slow, but a mode set is rare |
| **E. Bochs VBE natively** | a module writing the `VBE_DISPI` registers (index/data ports, or BAR 2's MMIO), framebuffer from BAR 0 via `pci` | yes, any size | yes (also VirtualBox) | no | done: the module `bochsvga`; useful for development only |
| **F. A native Radeon driver** | modesetting the Evergreen display engine, through AtomBIOS tables (an interpreter, as Linux's `atom.c`) | yes | no | yes | very large; only worth it for things VBE can't give (native panel timing without the ROM, several outputs) |
| **G. Plain VGA registers** | mode 12h (640x480x16, planar) or 13h (320x200x256) by programming the VGA registers, no BIOS | yes | yes | yes (the card is VGA-compatible) | small; low resolutions and planar memory; little more than text mode gives |
| **H. UEFI GOP** | the firmware's framebuffer, only when QOS boots through UEFI | no | with OVMF | for USB sticks (its only USB boot path) | needs a UEFI loader for QOS first: a separate project |
| **I. The mode the firmware left** | the E-350's display controller still has its logo's, 1280x768x32 (`Radeon.md`, "Pictures"): the module `radeon` shows a picture in it instead of the text, and goes back | between text and that mode | no | yes, works (2026-12-16) | done; only that one mode, and only if the firmware leaves one |

A and B give one mode for the whole run; C, D and E can change it later
(a program or a key choosing another resolution). A and B can be the
first step for any of C–E: the framebuffer, mapping and text drawing
(parts 2 and 3) are the same whoever set the mode.

Room in stage 2 for A:

- move the VBE part into the NASM side (`Src/include/bios.inc` has the
  real-mode switch already; the mode walk in real mode needs no
  `bios_interrupt` round trip per mode), or
- a small extra core file (for example `QVideo`) that stage 2 loads low
  and calls in real mode, or
- raise the limit: `QCore2` could have 13 sectors of the track if its
  `.rodata`/`.data` moved further up than `0x2000` (`DiskImage.md`), or
- keep the choice minimal in stage 2 (ask `4F01h` only for a few fixed
  mode numbers from the list, take the first that fits) and do the rest
  in QKernel.

The VBE details that matter for all of A–D: the mode list from `4F00h`
(VBE 2.0: `"VBE2"` in the buffer first), per mode `4F01h` (attributes:
supported, graphics, linear framebuffer; resolution, bits per pixel,
`BytesPerScanLine` (or `LinBytesPerScanLine` from VBE 3.0) as the
pitch, the colour masks, `PhysBasePtr`), `4F02h` with bit 14 set (linear
framebuffer) and bit 15 (don't clear) as wanted. Mode numbers above
`0x100` aren't fixed: only the table says what they are. `4F15h`
(DDC/EDID) gives the monitor's native resolution where the BIOS supports
it. VBE's protected-mode interface (VBE 2.0 function `0Ah`, VBE 3.0 PMID)
only covers banks, the display start and the palette, not setting modes.

### 2. Handing over and mapping

- `BootInfo` gets a framebuffer record: physical address (64 bits, for
  later), width, height, pitch in bytes, bits per pixel, the red, green
  and blue positions and sizes, and the VBE mode number; zero when the
  screen stays in text mode. Its `size` grows; QKernel checks it.
  Also the address of the BIOS font (below).
- QKernel maps it in the kernel area, like device memory but larger:
  1920x1080x32 is about 8MB, 2560x1600x32 about 16MB, so either the
  device window grows or the framebuffer gets a window of its own (next
  to `RAM_DISK_START`). Its frames are not RAM (the memory map says
  reserved or nothing), so the frame allocator leaves them alone.
- **Caching.** Uncached (`PCD`) writes are one bus transaction each:
  redrawing a full 1080p screen that way is slow (tens of milliseconds
  or more). The options:

  | Option | How | Notes |
  |---|---|---|
  | uncached, as device registers | nothing new | correct, slow; workable if only changed cells are drawn (`channels` does that already) |
  | write-combining through PAT | program `IA32_PAT` (MSR `0x277`) on every processor (the BSP in `paging::init`, each AP in `ap_main`, the same value everywhere) and choose the WC entry with the PTE's PAT/PCD/PWT bits (the PAT bit is bit 7 in a 4KB PTE) | built (`paging::init_attributes`, `memory::map_combining`); supported by the E-350 (Bobcat) and QEMU; every core must have the same PAT |
  | write-combining through an MTRR | a variable MTRR over the framebuffer, on every core | firmware often uses most MTRRs already; PAT is the more common way now |
  | a back buffer in RAM | draw into cached RAM, copy changed rectangles out | also needed for reading pixels back (reads from the framebuffer are very slow); costs as much RAM as the screen |

### 3. Drawing text into it

Once the screen is pixels, `0xB8000` shows nothing; every piece of code
that prints must draw glyphs instead.

- **The font.** `Ncurses.md` has the table (the VGA ROM font, a PSF2
  font such as Terminus, Unifont). One more source: the BIOS gives the
  address of its own 8x16 font (`INT 10h AX=1130h BH=06h`), in the video
  ROM below 1MB, which QKernel maps 1:1 already: stage 2 can pass the
  address, no font bytes in QOS. That is CP437, the same glyphs as now.
  A PSF2 font (4KB for 256 8x16 glyphs) in QKernel's `.rodata` or
  in `channels` is the alternative, needed for Unicode.
- **Stage 2** keeps printing in text mode if the mode is set at its very
  end (A) or in QKernel (B–E); it never draws pixels.
- **QKernel's early output and halt lines** (`qos/vga.h`, shared with
  stage 2): a second implementation behind the same functions for
  QKernel only, drawing cells from the font into the framebuffer, with
  the cell grid (columns, rows) from the mode (1024x768 with 8x16 is
  128x48). The halt line path must keep working without the heap and
  without `channels`.
- **`channels`' screen** (built: `canvas.cpp`): `screen.cpp` becomes one of
  two backends, text cells or pixels; `COLUMNS` and the lines per screen come
  from the mode instead of being constants; `composed[]` grows with them (heap
  rather than a fixed array). Its diff of composed against shown cells already
  keeps framebuffer writes to what changed. The hardware cursor becomes a
  drawn one (an inverted cell or an underline), blinking or not.
- **Colours.** The 16 VGA colours as a fixed palette; more (256, true
  colour) isn't there: the terminal emulator (`grid.cpp`) skips those
  sequences.

### 4. Choosing the mode, and the way back

- What to ask for: a fixed list (for example 1024x768x32, then 800x600x32,
  then text), the monitor's native size from EDID (`4F15h`; with VBE, only if
  the BIOS's mode list has that size), or a setting on the disk
  (`etc/display.conf`: it exists, read by the module `startup`: picture or
  text, and the size).
- Only 32 bits per pixel, or also 16 and 24 (the colour masks from the
  mode info say how; the drawing code then has two or three pixel
  writers).
- A way to boot in text mode without changing the disk: a key held at
  boot (stage 2 can read the keyboard through the BIOS, `INT 16h`), or a
  build flag, or the GRUB entry passing something (memdisk can't pass
  arguments to QOS; a second image would).
- If the mode set fails, QOS stays in text mode and says so on the
  screen and on COM1.

### 5. Programs: buffers, never the framebuffer

Built since 2026-12-16, simpler than below: the module `display` (`info`,
`write`, `show`: one picture per program, as large as the screen, copied into
the module; pixels `0x00RRGGBB`; `/dev/fb0`, `LinuxGraphics.md`). The
surfaces, events and the canvas are still a plan.

The direction: a program only ever gets buffers of its own. It draws
into them and hands over what changed; the module `display` puts it on
the screen when that program's terminal is shown. No program sees the
framebuffer, its address, its pitch or its pixel format, so:

- a program can't take the screen away (Alt+F1..F8 stay QKernel's), and
  one that crashes leaves nothing behind;
- the module composes, scales, converts the pixel format, and later
  places windows, without programs changing;
- the same API drives other displays: the G19's LCD (320x240, RGB565,
  `Usb.md` part 2; built apart from it, `/dev/fb1` of the module `g19`), a screen sent over the network, a file for tests;
- ports get one backend each: SDL2 (a QOS video driver over this API),
  and `ui` (`Ui.md`) a pixel backend.

The other ways considered: the framebuffer mapped into the program
(fastest, but one owner, a crash leaves its pixels, and every program
handles every pixel format), and pixels only through `ui` (waits for
`ui`).

#### Where the buffer lives

QOS has no memory shared between a program and a module yet (between
programs it has, `SharedMemory.md`). A module call
runs on the caller's own processor, in its address space, so the module can
read the caller's memory during the call. Two ways:

| Option | How | Cost |
|---|---|---|
| **a. Copied at `present`** | the buffer is the program's own (its heap); `present(surface, pixels, stride, rect)` copies the rectangle during the call (checked with `user_readable`) into the module's copy of the surface, then onto the screen if shown | nothing new in the kernel; but the copy runs with IF = 0: a full 1080p frame is 8MB, milliseconds with interrupts off, so `present` would copy at most so much per call (the runtime splits it), or only mark it and copy later; one copy more per frame; the module keeps a copy of each surface (RAM) to redraw it when its terminal comes back |
| **b. Shared pages** | `create_surface` takes frames and maps them twice: into the program (`USER`, writable, NX) and into the kernel area for the module; the program draws there, `present(surface, rect)` only says what changed | no copy into the module, the module can redraw any time; needs a kernel export that maps frames into the caller's space and a record so `program::unload` unmaps them (and later the same for `munmap`, `mmap` of `/dev/fb`-like files); tearing if the program draws while the module reads (double buffering below) |

With b, double buffering: two buffers per surface, `present` hands the
current one over and the program gets the other (as `eglSwapBuffers`
does); the module copies the handed-over one to the screen and returns
it. The copy to the screen doesn't tear where the card has two pictures
and changes between them by itself (`radeon`: built, for `display::show`,
`LinuxGraphics.md`); with one, without a vertical blank interrupt (VBE
gives none), it can.

#### The interface: two levels, as `ui` has

The module's exports (`qos/modules/display.h`, plain C++, handles, at
most 8 argument words) are small; programs are to use classes in the runtime
(`qos/runtime/display.h`, not built) that hide handles, strides and events, as
`qos/runtime/ui.h` does for `ui`.

**Fixed for programs:** one pixel format, 32 bits `0xAARRGGBB` in a
`std::uint32_t` (alpha used only by the drawing functions, not by the
screen); sizes in pixels; the top-left corner is (0, 0). The module
converts to the mode (32, 24 or 16 bits) when it copies.

Exports (sketch, names open):

```c++
namespace display {

using Id = std::uint32_t;	// a display or a surface; slot + generation
constexpr Id NONE = 0;

struct Info {			// copied out by describe
	std::uint32_t width, height;	// pixels
	std::uint32_t kind;		// SCREEN, LCD, ...
};

std::uint32_t display_count();
bool describe(Id display, std::span<char> info);	// an Info

// A surface on a display, tied to the caller's terminal: shown while that
// terminal is; width and height 0 = the display's size
Id create_surface(Id display, std::uint32_t width, std::uint32_t height, std::uint32_t flags);
bool destroy_surface(Id surface);

// Option a: the pixels from the caller's memory
bool present(Id surface, std::span<const char> pixels, std::uint32_t stride,
	std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height);
// Option b instead: where the pixels are (the caller's address), and
// present only names the rectangle
std::uintptr_t pixels(Id surface, std::uint32_t buffer);
bool present(Id surface, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height);

// Events on the topic "display" (key = the surface): SHOWN, HIDDEN
// (terminal switched), RESIZED (data[0] = width, data[1] = height: the
// mode or the window changed), later POINTER (the mouse)

} // namespace display
```

Keys keep coming through the program's terminal (streams), as now; the
raw key mode (`channels::set_mode`) helps games and editors in both text
and pixels.

The runtime's side (sketch):

```c++
qos::runtime::display::Surface surface;	// on display 0, its full size
auto canvas = surface.canvas();
canvas.fill(canvas.bounds(), qos::runtime::display::rgb(0, 0, 40));
canvas.line({10, 10}, {200, 120}, qos::runtime::display::WHITE);
canvas.text({10, 140}, "Hallo", qos::runtime::display::WHITE);
canvas.blit({300, 10}, image);		// an Image: pixels + size, alpha blended
surface.present();			// only what the canvas marked as changed
for (const auto &event : surface.events()) { ... }	// SHOWN, HIDDEN, RESIZED
```

- `Canvas`: a view over 32-bit pixels (span, width, height, stride) with
  clipping and a damage rectangle (or a few) that `present` sends; fill,
  lines, rectangles, blit with and without alpha, scaled blit, text with
  the font (the same PSF2 font as the console, or a bigger one), and
  sub-canvases (a rectangle of another, for widgets). Plain loops first;
  the copy and fill are where SSE2 pays.
- `Surface`: owns the handle and the buffer(s), `present()`,
  `resize()` on `RESIZED`, `events()`; skips drawing while `HIDDEN` if
  the program wants (`is_shown()`).
- `Image`: loaded from a file; which formats is open (a port of
  `stb_image`, or only an uncompressed format such as QOI or PPM to
  start).
- Frame pacing: `YIELD` with a time (the runtime's `every(ms, ...)` as
  in `ui`), so a program that animates rests between frames.
- picolibc/libposix side: none needed; SDL2's QOS video driver would
  sit on the runtime classes or on the exports directly.

## Steps

In dependency order; each ends with a check. The options chosen in parts
1, 2 and 5 decide what a step contains.

1. **The framebuffer handed over.** A mode set (part 1), the record in
   `BootInfo`, QKernel maps it and prints its size and address on COM1
   and fills the screen with a test pattern. Check: `./run.sh --headless`
   screenshot shows the pattern; `serial.log` has the mode line.
2. **QKernel's text in it.** `qos/vga.h`'s QKernel side draws glyphs; the
   boot lines and a test exception (from `mods/startup`) appear in the
   screenshot.
3. **`channels` in it.** The second screen backend; the terminals with the
   mode's rows and columns; Alt+F1..F8 and Shift+PageUp work (`KEYS=` in a
   headless run). Done (2026-12-16), without step 1's handover: the card's
   module gives the picture.
4. **Speed.** PAT write-combining (or the chosen alternative) on every
   core; measure a full-screen redraw in TSC cycles before and after,
   in QEMU and on the E-350 (through `probed`). Write-combining is done.
5. **The E-350.** The same image through `--flash`; since its screen
   can't be seen from here, a `probed` call that writes the framebuffer
   (or the back buffer) to a file on the data partition, fetched with
   `tools/probe.py`, shows what it shows.
6. **Choosing the mode and the text-mode fallback** (part 4).
7. **The module `display` and one surface** (so far without surfaces).
   Exports, the runtime's `Surface` and `Canvas`, a test program in
   `data/test` that draws a pattern and text; check: the headless screenshot,
   then Alt+F1 and back (`KEYS=`) redraws it (`HIDDEN`/`SHOWN`).
8. **Shared pages and double buffering** (if option b), then a second
   display (the G19's LCD) or SDL2, then mode changes at run time (C, D
   or E) if wanted.

## Open questions

1. Which way sets the mode (A–H), and whether QOS should change modes
   after boot at all.
2. Where the room for the VBE code comes from, if it is stage 2.
3. Uncached with diffs, write-combining, a back buffer, or WC plus a back
   buffer. Chosen for the terminals: write-combining, only changed cells.
4. The font: the BIOS's (address only, CP437) or a PSF2 font in QOS
   (Unicode, any size); and whether Unicode comes with it or later, with
   the terminal emulator of `Ncurses.md`. Chosen so far: the VGA's own font.
5. Which modes to prefer, which pixel formats to support, and how to ask
   for text mode at boot.
6. Programs: the buffer copied at `present` (a) or shared pages (b);
   the names; which image formats; whether surfaces are always the full
   screen at first or windows from the start.
