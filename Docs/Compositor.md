# A composited screen

Plan (2026-12-18). Built since, by another route: the Wayland server
(`sbin/wayland`, `Wayland.md`), a program that puts its clients' windows side by
side in its own `display` picture, the page of one terminal (3 ii with 4 c
below). Nothing of this is built in `display` itself. Programs ask for a rectangle of pixels,
width by height, perhaps with a wish about where, and a compositor puts them
next to each other on one screen. No two may overlap (for now). The choices
are open; this lists the options and what each costs. Related:
`Graphics.md` (part 5: buffers, never the framebuffer; the sketch of
surfaces), `LinuxGraphics.md` (`/dev/fb0`), `Ui.md`.

## What there is now

- The module `display` (`Src/modules/display/pictures.cpp`): **one picture
  per program, as large as the screen**, shown *instead of* the text of the
  program's terminal while that terminal is on the screen
  (`channels::cover`). At most 4 at a time (`MOST`: 1280x768 is 3.75MB of the
  kernel's heap, 32MB in the 32-bit image, about 1GB in the 64-bit one). The program writes pixels with `display::write`
  (copied into the module, at most 256KB per call: interrupts are off during
  the copy), `display::show` brings a whole picture onto the screen; the
  boot processor's loop draws the changed rows, in strips, flipping between
  the card's two pictures where `radeon`/`bochsvga` have them (no tearing).
- `channels` draws the terminals' text into the same framebuffer
  (`canvas.cpp`), only the cells that changed.
- Keys go to the terminal on the screen (Alt+F1..F8 switch); there is no
  mouse driver.
- Linux programs see the picture as `/dev/fb0` (`bin/linux`).

A compositor changes the first point: several pictures on the screen at
once, each smaller than the screen, placed by the system.

## The questions

### 1. What a program asks for

Width and height in pixels, and a wish about where that isn't a coordinate.
Options for the wish:

| | the program says | the compositor does | prior art |
|---|---|---|---|
| a. **Anchor** | one of 9 points (corners, edge middles, centre), or none | puts it as close to that point as it fits without overlap (searching outward from the point) | Wayland's layer-shell anchors, X11 gravity |
| b. **Edge + order** | an edge (top, bottom, left, right) or "the rest", and a place in the order along it | stacks along the edge, the "rest" area shrinks (docks, panels, a status bar) | layer-shell's exclusive zones, X11 struts |
| c. **Grid cells** | a size and wish in cells of a fixed grid (e.g. 12 by 8) instead of pixels | places on the grid, first free cell from the wish; leftover pixels are gaps | tiling window managers, CSS grid |
| d. **Order only** | nothing, or a priority | places in creation (or priority) order, row by row, as text flows | a dashboard of tiles |
| e. **Named slots** | a slot name from a layout in `etc/` (`clock`, `main`, `log`) | the slot's rectangle; the size is the slot's, the program's only a wish | kiosk and dashboard systems |

Combinations work (b for panels, a or d for the rest). What tells them apart:
how much the program knows about the screen (a and d nothing, c the grid,
e only names), whether the user can arrange things without changing programs
(e: in a file), and how hard the placement code is (d and e simple, a a
search over free rectangles, b a shrinking rectangle).

### 2. When it doesn't fit

The kernel's rule is to try once and say what happened. Options:

- **Refused**: the call fails (no room); the program may ask for less.
- **Smaller**: the compositor offers the largest that fits there, the
  program accepts or not (two calls).
- **Waiting/hidden**: accepted but not shown until room comes free (an event
  when it is). Takes state and an event; the program can't tell when.

And when the screen changes (another mode, a smaller second screen), every
surface is placed again in the same order: one that no longer fits is
refused or hidden the same way.

### 3. The screen and the terminals

| | how | cost |
|---|---|---|
| i. **A page per terminal** | each terminal is a page: its surfaces, and the terminal's text in what is left (or in a surface of its own the shell asks for). Alt+F switches pages as now | closest to now (`display` already ties a picture to a terminal); a program's surfaces go where its output goes |
| ii. **One composited page** | one terminal number (or a key) is the desktop with every surface; the other terminals stay text | text work untouched; a separate world for graphical programs |
| iii. **Everything composited** | each terminal is itself a surface (`channels` a client of the compositor), Alt+F moves the keyboard between them | the most uniform; `channels` loses the framebuffer and draws into a surface; the boot output and QKernel's halt lines still need the screen directly |

### 4. Where the pixels live

From `Graphics.md` part 5, with the compositor's numbers:

| | how | cost |
|---|---|---|
| a. **Copied in** (as now) | `write` copies into the module's copy of the surface, at most so much per call (interrupts off) | nothing new in the kernel; a copy per frame; the kernel heap (32MB in the 32-bit image) bounds the total: many small surfaces fit better than today's full-screen ones, but the heap is shared with everything else |
| b. **Shared frames** | the module takes frames, maps them into the program (writable, NX) and into the kernel's area; the program draws in place, `show` names the rectangle | no copy, the total no longer bound by the heap; needs a kernel export that maps frames into a program and unmaps them at `program::unload`; frames above 4GB can't be in the kernel's area without a window; a kernel change: the user's choice (`qos-kernel` skill) |
| c. **A compositor program** in ring 3 (a server) | programs hand pixels to a program that owns the screen | needs memory shared between programs (there since 2026-12-19, `SharedMemory.md`); the screen itself given to ring 3, or, as the Wayland server does, the program's own `display` picture |

### 5. Composing

No overlap makes it simple: each surface's changed rows are copied straight
to its rectangle, nothing is blended, there is no stacking order. Open:

- **A frame per surface** (a border, a title with the program's name), drawn
  by the compositor and counted in the space it takes, or nothing at all.
- **The background**: one colour, or a picture.
- **Tearing**: the card's two pictures (radeon, bochsvga) flip once all
  surfaces that changed in this frame are copied; with several programs
  calling `show` at their own times, either the compositor gathers them per
  frame of the screen, or each `show` flips (more flips, each one a wait).
- **Pixel formats** stay one (32 bits `0x00RRGGBB`), as now.

### 6. Input

Without a mouse, focus moves by keyboard only:

- a key (through `hotkeys`) to the next surface; the focused one gets a
  marked frame;
- keys go to the focused surface's program; through its terminal as now, or
  as events on a `display` topic (`KEY` with the surface as key).

A mouse (PS/2 in QEMU, USB HID on the E-350: `Usb.md`) would add pointer
events and focus by clicking; not needed for the first steps.

### 7. Events for the program

On a `display` topic, key = the surface (`Graphics.md`'s sketch): `PLACED`
(its rectangle, if programs may know it), `SHOWN`/`HIDDEN` (page switched,
or no room after a mode change), `FOCUSED`/`UNFOCUSED`, `RESIZED` (if 2's
"smaller" is chosen).

### 8. Linux programs

`/dev/fb0` reports the screen's size. With a compositor, `bin/linux` could
ask for a surface of a size it is given (an environment variable or an
argument, e.g. `QOS_FB=640x400`) and report that size to the program, so Doom
takes a tile instead of the screen. A program that asks for the screen's
whole size gets it only if nothing else is there.

## Interface sketch (names open)

```c++
namespace display {

using Surface = std::uint32_t;	// slot + generation
constexpr Surface NO_SURFACE = 0;

enum class Wish : std::uint32_t { ANYWHERE, TOP_LEFT, TOP, TOP_RIGHT, LEFT, CENTRE, RIGHT, BOTTOM_LEFT, BOTTOM, BOTTOM_RIGHT };

// A surface width x height for the caller, placed after wish; NO_SURFACE
// if it doesn't fit (or a reason, if 2 is "refused" with reasons)
Surface create(std::uint32_t width, std::uint32_t height, Wish wish);
bool destroy(Surface surface);

// as now, per surface: pixels at offset, then show
std::uint32_t write(Surface surface, std::uint32_t offset, std::span<const char> pixels);
void show(Surface surface);

} // namespace display
```

The full-screen picture of today stays as a surface of the screen's size
with no wish, so `write`/`show` without a surface (and `/dev/fb0`) keep
working.

## Steps

1. Surfaces in `display`: several per program, any size, still one per
   terminal page shown (3 i or ii), placed by the chosen rule (1); a test
   program that asks for three and fills them, checked by a headless
   screenshot; the refusal when the fourth doesn't fit.
2. The terminal's text beside the surfaces (3 i) or the desktop page (3 ii).
3. Focus and keys (6), events (7).
4. `bin/linux` with a surface size (8): Doom in a tile next to another
   program.
5. If wanted: shared frames (4 b), a frame per surface, a mouse.

## Open questions

1. The placement rule (1 a–e, or a combination).
2. Refused, smaller or waiting (2).
3. Per terminal, one desktop, or everything composited (3).
4. Copied or shared frames (4); shared frames are a kernel choice.
5. Frames and titles drawn by the compositor, or bare pixels.
6. Whether programs learn where they are (`PLACED` with coordinates) or only
   that they are shown.
