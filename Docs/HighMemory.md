# Memory above 4GB

Built on 2026-12-17. QOS uses all the memory there is, as far as the processor
reaches, with programs of 32 bits as before: they can't tell. (The 64-bit image, built
since, gives its programs addresses above 4GB too: `LongMode.md`.)

| Machine | RAM the BIOS lists | Before | Now |
|---|---|---|---|
| the E-350, 4GB (one slot, at most 8GB, DDR3 SO-DIMM) | 3.7GB, of which 1GB at 4GB to 5GB (`references/e350/iomem.txt`) | 2681MB | 3705MB |
| QEMU, `-m 6144` | 6143MB | 3069MB | 6124MB free after the boot |

Devices take part of the first 4GB of addresses (on the E-350 from 2.6GB on, with
the graphics chip's own memory), so the chipset puts the RAM that would be there
above the line.

A 32-bit program still never has more than its own addresses reach, `0x00400000` to
`0xE0000000`, some 3.5GB less its libraries and stacks: more memory means more
programs at once, not bigger ones.

## Low and high frames

`qos::frames` (`qos/kernel/frames.h`) knows two kinds of 4KB frames:

- **low**, below 4GB (`allocate_low`, `allocate_contiguous`): for devices
  (`memory::allocate_dma`), the kernel heap (`e1000` and `r8169` give their cards
  buffers from `new`), kernel stacks, modules, and page tables. The table CR3 points
  to has to be low, as CR3 has 32 bits; the others are few (6MB for a program of 3GB).
- **high**, above it, only for what the processor alone reaches, through page
  tables: programs' pages (`allocate`: `map_user_pages`, `grow_heap`, `copy_user_pages`)
  and libraries' (`loading/linker/`), and memory shared between programs
  (`shared_pages.cpp`, `/tmp`'s blocks included). No device reads or writes a program's pages itself:
  the disk, the network cards, sound and USB all copy. Whoever changes that has to
  think of this.

**High first**: `allocate` gives a low frame only when no high one is left. So low
memory stays for what can't use any other, and a mistake with high frames would
show at once, with every program, instead of only when the memory is nearly full.

## A frame is a number

`enum class Frame : std::uint32_t`, its physical address / 4096. 32 bits of numbers
reach 16TB. The address itself, which may need more than 32 bits, only exists in
`paging.cpp`, where an entry is written or read (`make_entry`, `frame_of`). The type
keeps the two apart: an address where a number belongs doesn't compile. The mistake
to fear here is a high address cut to a low one, so that two pages share a frame.
`memory::physical` gives a driver 0 for a high frame, never a part of its address.

## The lists

Each kind has a list, a bit per frame (`FrameUsage`): 1 is in use. The low one is in
QKernel's `.bss` (128KB, always 4GB). The high one is as long as the memory needs, 32KB
per GB, made by `frames::init_high` with `device_memory::allocate_contiguous` (low frames,
mapped for good). It ends at the highest usable range of the BIOS's map, or at what
the processor can address (CPUID `0x80000008`; the E-350: 36 bits, 64GB): an entry with
a higher bit would fault. With classic paging (`QOS_PAE=0`) there is none.

`memory::free_frames()` and `usable_frames()` are of both kinds, `free_low_frames()` says
how many of the free ones are low.

## Testing

`data/test/frametest [MEGABYTES] [COPIES] [SECONDS]`: copies of a program each take that
much memory and write into every page whose it is; when all have (after SECONDS), each
looks whether that is still there. New pages must be zeros; half is given back and
taken again; at the end everything must be free (not if other programs start or
end meanwhile).

| | Copies | What it used |
|---|---|---|
| QEMU `-m 4096`, 2 and 6 processors | 4 of 800MB | all high memory, then low |
| QEMU `-m 6144`, IDE | 4 of 1200MB | the same |
| QEMU `-m 6144`, `q35` with AHCI | 4 of 1000MB | 4GB high |
| QEMU `-m 6144`, `QOS_PAE=0` | 4 of 500MB | low only |
| the E-350 | 4 of 800MB | all 1GB high, then low |
| the E-350, with a film, the card reader and 20MB over the network at once | 4 of 700MB | every page its own, the files the same |

The other programs of `data/test` run in high memory too, with the results they had
before.

## Not in it

A 32-bit program with more than its 3.5GB (a 64-bit one maps pages above 4GB
with `MAP_PAGES`); files kept in unused
memory (a cache for `fs`); `mmap` of devices above 4GB. (Modules map those: `memory::map_device`
reaches what the processor addresses.)
