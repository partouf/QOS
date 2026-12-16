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
| 3 | start the copy engine, the ring test (`CAFEDEAD` becomes `DEADBEEF`) | |
| 4 | fill and copy, with a fence; how fast | |

Not planned: shaders and 3D (these do need firmware), screen modes
(`Docs/Graphics.md`), interrupts, normal memory, use by programs.

At boot only step 1 runs, which just reads. The rest runs when asked through
an export, so a card that hangs the machine doesn't hang the next boot.

## The E-350's, as the BIOS left it (read on 2026-12-16)

| Register | | Value | |
|---|---|---|---|
| memory size | `0x5428` | `0x18000000` | 384MB, in bytes (newer ones: in MB) |
| memory location | `0x2024` | `0x0F170F00` | the GPU sees it at `0xF00000000` to `0xF17FFFFFF` |
| copy engine's ring control | `0xD000` | 0 | off |
| page table control | `0x1410` | 0 | off: GPU addresses are used as they are |
| system aperture, low and high | `0x2034`, `0x2038` | 0, 0 | not set: Linux sets it to the card's memory |
| screen's address | `0x6810` | `0x00100000` (high: `0xF`) | 1MB into the memory |

BAR 0 (`0xC0000000`) shows the first 256MB of the memory, BAR 2
(`0xFEB00000`, 256KB) the registers. The module uses the last 1MB of those
256MB (`video_memory.h`).
