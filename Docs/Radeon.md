# The module `radeon`: AMD GPUs of the Evergreen generation

For the GPU in the E-350 (Radeon HD 6310, "Palm", `1002:9802`): the GPU fills
and copies memory itself and tells when it is done. One module per kind of
GPU: cards that work differently, newer AMD ones included, get their own.
What they share (a ring of commands, fences, waiting with a time limit) can
be linked into each once a second one exists.

The method follows a description of driving a newer AMD GPU (RDNA 3). The
order and the ideas are the same here, the registers and commands aren't:
those are Linux's (`drivers/gpu/drm/radeon`: `evergreend.h`, `evergreen.c`,
`r600_dma.c`). Much of the newer ones isn't there: no signed firmware (the
copy engine needs none at all), no scheduler, and the BIOS has already
started the card.

## Steps

| | | |
|---|---|---|
| 1 | identify: the card, its registers (BAR 2), how much memory | works on the E-350 (2026-12-16) |
| 2 | reach its memory: a piece of 1MB, written and read back | works on the E-350 (2026-12-16) |
| 3 | start the copy engine, the ring test (`CAFEDEAD` becomes `DEADBEEF`) | works on the E-350 (2026-12-16) |
| 4 | fill and copy, with a fence; how fast | works on the E-350 (2026-12-16) |
| 5 | pictures instead of the text screen, drawn by the GPU | works on the E-350 (2026-12-16; edges and colours right on its monitor) |

Not planned: shaders and 3D (these do need firmware), setting screen modes
(`Docs/Graphics.md`), interrupts, normal memory, use by programs.

When the module starts, only step 1 runs, which just reads. The rest runs when
asked through an export. With `terminals picture` in `etc/display.conf` (the
default) the module `startup` asks at every boot: `terminals text` is the way
out if a card hangs there.

## How it works

| File | What |
|---|---|
| `cards.cpp` | finding the card |
| `video_memory.cpp` | the module's 1MB of its memory; the flush after writing there and before reading what the GPU wrote |
| `ring.cpp` | commands in a ring: nothing in it is this card's |
| `copy_packets.h` | the copy engine's commands: write a word, fill, copy, fence |
| `copy_engine.cpp` | `Session`: the engine for one user, commands, `finish()`; switched on by the first, then left on |
| `screen.cpp` | pictures ("Pictures" below) |
| `hdmi.cpp` | sound along with the picture (`Sound.md`) |
| `registers.h` | the registers |
| `engine_tests.cpp` | `test_engine`, `test_copy`, `measure` |

A `Session` has the engine to itself. It sets the system aperture to the
card's memory (Linux does that with the screen off; here it stays on, which
goes well), then the ring, and switches the engine on. `finish()` adds a
fence, a number the engine writes once everything before it is done, tells
the engine how far the ring goes (its write pointer) and looks for that
number, for at most 100 ms. Everything is in the card's own memory: normal
memory would need page tables.

Measured on the E-350, in MB/s (`radeon::measure`):

| | Fill | Copy |
|---|---|---|
| the GPU, the card's memory, 16MB at a time | 6,200 | 3,500 |
| the processor, the card's memory (uncached) | 56 | 8 |
| the processor, normal memory, 128KB at a time (its caches) | 5,000 | 2,500 |

The pictures (below) are mapped write-combining instead
(`memory::map_combining`, the page attribute table's entry 4, set on every
core by `paging::init_attributes`): the processor fills them at 2,500 MB/s.
Reading from the card's memory stays slow.

## Pictures

No mode is set. The BIOS leaves the display controller with one, 1280x768
with 32 bits a pixel, one row after the other (from its logo, probably), sent
out as 1280x720 at 50 Hz; a bit (`0x330`, bit 0) has the VGA part's text shown
instead. `screen.cpp` clears that bit and points the controller at a picture
of its own, and puts both back for the text, which the VGA part goes on
drawing meanwhile. Without such a mode (another machine, another monitor)
it says `NO_MODE`: then a mode has to be set first (`Docs/Graphics.md`).

There are two pictures: the GPU draws in the one that isn't shown, `flip`
shows it from the next frame on. `screen_on`, `fill`, `copy`, `put` (pixels
from the processor, for text), `flip` and `screen_off` are for trying this out
through `probed`: clearances 0 to 2 only. `text_on` has the terminals drawn in a
picture (`Graphics.md`), and gives `channels` the other one to draw whole
pictures of programs in, with the same flip (`LinuxGraphics.md`). While pictures are on, nothing that is printed shows,
an exception's line neither.

Measured with a script in `probed` (2026-12-16): 42,600 fills of one pixel, 666
fills or 455 copies of the whole screen per second; an animation (a field of
1276x398 pixels and five boxes a frame) at 50 frames per second, the
monitor's rate.

## The E-350's, as the BIOS left it (read on 2026-12-16)

| Register | | Value | |
|---|---|---|---|
| memory size | `0x5428` | `0x18000000` | 384MB, in bytes (newer ones: in MB) |
| memory location | `0x2024` | `0x0F170F00` | the GPU sees it at `0xF00000000` to `0xF17FFFFFF` |
| copy engine's ring control | `0xD000` | 0 | off |
| page table control | `0x1410` | 0 | off: GPU addresses are used as they are |
| system aperture, low and high | `0x2034`, `0x2038` | 0, 0 | not set: Linux sets it to the card's memory |
| screen's address | `0x6810` | `0x00100000` (high: `0xF`) | 1MB into the memory |

BAR 0 (`0xC0000000`) shows the first 256MB of the memory, BAR 2 (`0xFEB00000`,
256KB) the registers. The module uses the last 1MB of those 256MB, and of the
32MB below it what the pictures and `measure` need (`video_memory.h`).
