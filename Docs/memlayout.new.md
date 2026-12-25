# Memory layout (new): two programs' address spaces

The 64-bit image's address spaces after K1, QKernel in the upper half
(`KernelAddressSpace.md`; before: `memlayout.old.md`), printed by
`data/bin/pages` (the debug call `DEBUG_PAGES`, `qos/abi/syscall.h`) in
QEMU on 2026-12-20: `pages` itself (no argument) and `sbin/probed`
(program 1). One line per run of pages next to each other with the same
flags in one part of the layout: from, to, how many, user or kernel,
rights, flags, the first frame (`on`: the others one after another), the
part of the layout.

What changed: nothing of the kernel is in the lower half any more. The
same 4MB (low memory and QKernel, the same frames) is at
`0xFFFFFFFF80000000`, where QKernel runs, and the kernel area (kernel
stacks, modules, kernel heap, device memory) at `0xFFFFFFFFE0000000`: the
32-bit image's addresses with the upper 32 bits set. (Since this dump the
kernel heap has moved to `0xFFFFFFFF80400000`, after the low 4MB, where it
may grow to 1020MB: `qos/kernel/paging.h`.) Programs may use the
low addresses from `0x10000`. Still as before: the low memory outside
QKernel is mapped writable and executable (now at the top), and its free
frames are also handed out for other uses (kernel stacks, the heap), so
those are seen twice.

## `data/bin/pages` (program 5)

```
Pages of program 0x 5 data/bin/pages, space 0x  973000: from, to, pages, rights, frames (on: one after another), area
  0x          400000..0x          404000 0x    4 user   r-x frames 0x   974 scattered  program (image, MAP_PAGES)
  0x          404000..0x          405000 0x    1 user   r-- frames 0x   979  program (image, MAP_PAGES)
  0x          405000..0x          406000 0x    1 user   rw- frames 0x   97A  program (image, MAP_PAGES)
  0x        1AE73000..0x        1AE74000 0x    1 user   rw- frames 0x   B99  heap
  0x        DF79D000..0x        DF89D000 0x  100 user   rw- frames 0x   97B scattered  stack
  0x        DFF00000..0x        DFF01000 0x    1 user   r-x shared frames 0x   162  trampolines
  0xFFFFFFFF80000000..0xFFFFFFFF80100000 0x  100 kernel rwx frames 0x     0 on  top 2GB: low memory (BIOS, video, AP start)
  0xFFFFFFFF80100000..0xFFFFFFFF80117000 0x   17 kernel r-x frames 0x   100 on  top 2GB: QKernel
  0xFFFFFFFF80117000..0xFFFFFFFF8011E000 0x    7 kernel r-- frames 0x   117 on  top 2GB: QKernel
  0xFFFFFFFF8011E000..0xFFFFFFFF801D0000 0x   B2 kernel rw- frames 0x   11E on  top 2GB: QKernel
  0xFFFFFFFF801D0000..0xFFFFFFFF80400000 0x  230 kernel rwx frames 0x   1D0 on  top 2GB: low memory
  0xFFFFFFFFE0001000..0xFFFFFFFFE0005000 0x    4 kernel rw- frames 0x   1D0 on  kernel stacks
  0xFFFFFFFFE0006000..0xFFFFFFFFE000A000 0x    4 kernel rw- frames 0x   1D5 on  kernel stacks
  0xFFFFFFFFE000B000..0xFFFFFFFFE000F000 0x    4 kernel rw- frames 0x   1D9 on  kernel stacks
  0xFFFFFFFFE0010000..0xFFFFFFFFE0014000 0x    4 kernel rw- frames 0x   1DD on  kernel stacks
  0xFFFFFFFFE0015000..0xFFFFFFFFE0019000 0x    4 kernel rw- frames 0x   1E1 on  kernel stacks
  0xFFFFFFFFE001A000..0xFFFFFFFFE001E000 0x    4 kernel rw- frames 0x   481 on  kernel stacks
  0xFFFFFFFFE001F000..0xFFFFFFFFE0021000 0x    2 kernel rw- frames 0x   5D3 on  kernel stacks
  0xFFFFFFFFE0022000..0xFFFFFFFFE0026000 0x    4 kernel rw- frames 0x   5D5 on  kernel stacks
  0xFFFFFFFFE0027000..0xFFFFFFFFE0029000 0x    2 kernel rw- frames 0x   738 on  kernel stacks
  0xFFFFFFFFE002A000..0xFFFFFFFFE002E000 0x    4 kernel rw- frames 0x   73A on  kernel stacks
  0xFFFFFFFFE002F000..0xFFFFFFFFE0033000 0x    4 kernel rw- frames 0x   73E on  kernel stacks
  0xFFFFFFFFE0034000..0xFFFFFFFFE0038000 0x    4 kernel rw- frames 0x   851 on  kernel stacks
  0xFFFFFFFFE0039000..0xFFFFFFFFE003D000 0x    4 kernel rw- frames 0x   96A on  kernel stacks
  0xFFFFFFFFE003E000..0xFFFFFFFFE0042000 0x    4 kernel rw- frames 0x   A7E on  kernel stacks
  0xFFFFFFFFE0800000..0xFFFFFFFFE0801000 0x    1 kernel r-- frames 0x   1E5  modules
  0xFFFFFFFFE0801000..0xFFFFFFFFE0802000 0x    1 kernel r-x frames 0x   1E6  modules
  0xFFFFFFFFE0802000..0xFFFFFFFFE0804000 0x    2 kernel r-- frames 0x   1E7 on  modules
  0xFFFFFFFFE0804000..0xFFFFFFFFE0805000 0x    1 kernel rw- frames 0x   1E9  modules
  0xFFFFFFFFE0805000..0xFFFFFFFFE0807000 0x    2 kernel r-- frames 0x   1EB on  modules
  0xFFFFFFFFE0807000..0xFFFFFFFFE080B000 0x    4 kernel r-x frames 0x   1ED on  modules
  0xFFFFFFFFE080B000..0xFFFFFFFFE080D000 0x    2 kernel r-- frames 0x   1F1 on  modules
  0xFFFFFFFFE080D000..0xFFFFFFFFE0822000 0x   15 kernel rw- frames 0x   1F3 scattered  modules
  0xFFFFFFFFE0822000..0xFFFFFFFFE0825000 0x    3 kernel r-- frames 0x   24F on  modules
  0xFFFFFFFFE0825000..0xFFFFFFFFE0839000 0x   14 kernel r-x frames 0x   252 on  modules
  0xFFFFFFFFE0839000..0xFFFFFFFFE083E000 0x    5 kernel r-- frames 0x   266 on  modules
  0xFFFFFFFFE083E000..0xFFFFFFFFE0847000 0x    9 kernel rw- frames 0x   26B on  modules
  0xFFFFFFFFE0847000..0xFFFFFFFFE0848000 0x    1 kernel r-- frames 0x   274  modules
  0xFFFFFFFFE0848000..0xFFFFFFFFE0849000 0x    1 kernel r-x frames 0x   275  modules
  0xFFFFFFFFE0849000..0xFFFFFFFFE084B000 0x    2 kernel r-- frames 0x   276 on  modules
  0xFFFFFFFFE084B000..0xFFFFFFFFE084C000 0x    1 kernel rw- frames 0x   278  modules
  0xFFFFFFFFE084C000..0xFFFFFFFFE084D000 0x    1 kernel r-- frames 0x   279  modules
  0xFFFFFFFFE084D000..0xFFFFFFFFE084E000 0x    1 kernel r-x frames 0x   27A  modules
  0xFFFFFFFFE084E000..0xFFFFFFFFE0850000 0x    2 kernel r-- frames 0x   27B on  modules
  0xFFFFFFFFE0850000..0xFFFFFFFFE0851000 0x    1 kernel rw- frames 0x   27D  modules
  0xFFFFFFFFE0851000..0xFFFFFFFFE0853000 0x    2 kernel r-- frames 0x   27E on  modules
  0xFFFFFFFFE0853000..0xFFFFFFFFE085A000 0x    7 kernel r-x frames 0x   280 on  modules
  0xFFFFFFFFE085A000..0xFFFFFFFFE085D000 0x    3 kernel r-- frames 0x   287 on  modules
  0xFFFFFFFFE085D000..0xFFFFFFFFE0881000 0x   24 kernel rw- frames 0x   28A on  modules
  0xFFFFFFFFE0881000..0xFFFFFFFFE0882000 0x    1 kernel r-- frames 0x   2BD  modules
  0xFFFFFFFFE0882000..0xFFFFFFFFE0885000 0x    3 kernel r-x frames 0x   2BE on  modules
  0xFFFFFFFFE0885000..0xFFFFFFFFE0887000 0x    2 kernel r-- frames 0x   2C1 on  modules
  0xFFFFFFFFE0887000..0xFFFFFFFFE0888000 0x    1 kernel rw- frames 0x   2C3  modules
  0xFFFFFFFFE0888000..0xFFFFFFFFE0889000 0x    1 kernel r-- frames 0x   2C4  modules
  0xFFFFFFFFE0889000..0xFFFFFFFFE088A000 0x    1 kernel r-x frames 0x   2C5  modules
  0xFFFFFFFFE088A000..0xFFFFFFFFE088C000 0x    2 kernel r-- frames 0x   2C6 on  modules
  0xFFFFFFFFE088C000..0xFFFFFFFFE088D000 0x    1 kernel rw- frames 0x   2C8  modules
  0xFFFFFFFFE088D000..0xFFFFFFFFE088E000 0x    1 kernel r-- frames 0x   2C9  modules
  0xFFFFFFFFE088E000..0xFFFFFFFFE088F000 0x    1 kernel r-x frames 0x   2CA  modules
  0xFFFFFFFFE088F000..0xFFFFFFFFE0891000 0x    2 kernel r-- frames 0x   2CB on  modules
  0xFFFFFFFFE0891000..0xFFFFFFFFE0892000 0x    1 kernel rw- frames 0x   2CD  modules
  0xFFFFFFFFE0892000..0xFFFFFFFFE0893000 0x    1 kernel r-- frames 0x   3D3  modules
  0xFFFFFFFFE0893000..0xFFFFFFFFE0895000 0x    2 kernel r-x frames 0x   3D4 on  modules
  0xFFFFFFFFE0895000..0xFFFFFFFFE0897000 0x    2 kernel r-- frames 0x   3D6 on  modules
  0xFFFFFFFFE0897000..0xFFFFFFFFE0898000 0x    1 kernel rw- frames 0x   3D8  modules
  0xFFFFFFFFE0898000..0xFFFFFFFFE0899000 0x    1 kernel r-- frames 0x   3D9  modules
  0xFFFFFFFFE0899000..0xFFFFFFFFE089A000 0x    1 kernel r-x frames 0x   3DA  modules
  0xFFFFFFFFE089A000..0xFFFFFFFFE089C000 0x    2 kernel r-- frames 0x   3DB on  modules
  0xFFFFFFFFE089C000..0xFFFFFFFFE089D000 0x    1 kernel rw- frames 0x   3DD  modules
  0xFFFFFFFFE089D000..0xFFFFFFFFE089F000 0x    2 kernel r-- frames 0x   3DE on  modules
  0xFFFFFFFFE089F000..0xFFFFFFFFE08AA000 0x    B kernel r-x frames 0x   3E0 on  modules
  0xFFFFFFFFE08AA000..0xFFFFFFFFE08AD000 0x    3 kernel r-- frames 0x   3EB on  modules
  0xFFFFFFFFE08AD000..0xFFFFFFFFE08AE000 0x    1 kernel rw- frames 0x   3EE  modules
  0xFFFFFFFFE08AE000..0xFFFFFFFFE08B0000 0x    2 kernel r-- frames 0x   3F9 on  modules
  0xFFFFFFFFE08B0000..0xFFFFFFFFE08B2000 0x    2 kernel r-x frames 0x   3FB on  modules
  0xFFFFFFFFE08B2000..0xFFFFFFFFE08B4000 0x    2 kernel r-- frames 0x   3FD on  modules
  0xFFFFFFFFE08B4000..0xFFFFFFFFE08B5000 0x    1 kernel rw- frames 0x   3FF  modules
  0xFFFFFFFFE08B5000..0xFFFFFFFFE08B6000 0x    1 kernel r-- frames 0x   400  modules
  0xFFFFFFFFE08B6000..0xFFFFFFFFE08B7000 0x    1 kernel r-x frames 0x   401  modules
  0xFFFFFFFFE08B7000..0xFFFFFFFFE08B9000 0x    2 kernel r-- frames 0x   402 on  modules
  0xFFFFFFFFE08B9000..0xFFFFFFFFE08BA000 0x    1 kernel rw- frames 0x   404  modules
  0xFFFFFFFFE08BA000..0xFFFFFFFFE08BB000 0x    1 kernel r-- frames 0x   405  modules
  0xFFFFFFFFE08BB000..0xFFFFFFFFE08BC000 0x    1 kernel r-x frames 0x   406  modules
  0xFFFFFFFFE08BC000..0xFFFFFFFFE08BE000 0x    2 kernel r-- frames 0x   407 on  modules
  0xFFFFFFFFE08BE000..0xFFFFFFFFE08BF000 0x    1 kernel rw- frames 0x   409  modules
  0xFFFFFFFFE08BF000..0xFFFFFFFFE08C0000 0x    1 kernel r-- frames 0x   40A  modules
  0xFFFFFFFFE08C0000..0xFFFFFFFFE08C1000 0x    1 kernel r-x frames 0x   40B  modules
  0xFFFFFFFFE08C1000..0xFFFFFFFFE08C3000 0x    2 kernel r-- frames 0x   40C on  modules
  0xFFFFFFFFE08C3000..0xFFFFFFFFE08C6000 0x    3 kernel rw- frames 0x   40E on  modules
  0xFFFFFFFFE08C6000..0xFFFFFFFFE08C7000 0x    1 kernel r-- frames 0x   411  modules
  0xFFFFFFFFE08C7000..0xFFFFFFFFE08C8000 0x    1 kernel r-x frames 0x   412  modules
  0xFFFFFFFFE08C8000..0xFFFFFFFFE08CA000 0x    2 kernel r-- frames 0x   413 on  modules
  0xFFFFFFFFE08CA000..0xFFFFFFFFE08CB000 0x    1 kernel rw- frames 0x   415  modules
  0xFFFFFFFFE08CB000..0xFFFFFFFFE08CC000 0x    1 kernel r-- frames 0x   416  modules
  0xFFFFFFFFE08CC000..0xFFFFFFFFE08D3000 0x    7 kernel r-x frames 0x   417 on  modules
  0xFFFFFFFFE08D3000..0xFFFFFFFFE08D5000 0x    2 kernel r-- frames 0x   41E on  modules
  0xFFFFFFFFE08D5000..0xFFFFFFFFE08D6000 0x    1 kernel rw- frames 0x   420  modules
  0xFFFFFFFFE08D6000..0xFFFFFFFFE08D7000 0x    1 kernel r-- frames 0x   421  modules
  0xFFFFFFFFE08D7000..0xFFFFFFFFE08DA000 0x    3 kernel r-x frames 0x   422 on  modules
  0xFFFFFFFFE08DA000..0xFFFFFFFFE08DC000 0x    2 kernel r-- frames 0x   425 on  modules
  0xFFFFFFFFE08DC000..0xFFFFFFFFE08DD000 0x    1 kernel rw- frames 0x   427  modules
  0xFFFFFFFFE08DD000..0xFFFFFFFFE08DE000 0x    1 kernel r-- frames 0x   428  modules
  0xFFFFFFFFE08DE000..0xFFFFFFFFE08DF000 0x    1 kernel r-x frames 0x   429  modules
  0xFFFFFFFFE08DF000..0xFFFFFFFFE08E1000 0x    2 kernel r-- frames 0x   42A on  modules
  0xFFFFFFFFE08E1000..0xFFFFFFFFE08E2000 0x    1 kernel rw- frames 0x   42C  modules
  0xFFFFFFFFE08E2000..0xFFFFFFFFE08E3000 0x    1 kernel r-- frames 0x   42D  modules
  0xFFFFFFFFE08E3000..0xFFFFFFFFE08E4000 0x    1 kernel r-x frames 0x   42E  modules
  0xFFFFFFFFE08E4000..0xFFFFFFFFE08E6000 0x    2 kernel r-- frames 0x   42F on  modules
  0xFFFFFFFFE08E6000..0xFFFFFFFFE08E7000 0x    1 kernel rw- frames 0x   431  modules
  0xFFFFFFFFE08E7000..0xFFFFFFFFE08E8000 0x    1 kernel r-- frames 0x   432  modules
  0xFFFFFFFFE08E8000..0xFFFFFFFFE08EA000 0x    2 kernel r-x frames 0x   433 on  modules
  0xFFFFFFFFE08EA000..0xFFFFFFFFE08EC000 0x    2 kernel r-- frames 0x   435 on  modules
  0xFFFFFFFFE08EC000..0xFFFFFFFFE08ED000 0x    1 kernel rw- frames 0x   437  modules
  0xFFFFFFFFE08ED000..0xFFFFFFFFE08EE000 0x    1 kernel r-- frames 0x   438  modules
  0xFFFFFFFFE08EE000..0xFFFFFFFFE08F0000 0x    2 kernel r-x frames 0x   439 on  modules
  0xFFFFFFFFE08F0000..0xFFFFFFFFE08F2000 0x    2 kernel r-- frames 0x   43B on  modules
  0xFFFFFFFFE08F2000..0xFFFFFFFFE08F3000 0x    1 kernel rw- frames 0x   43D  modules
  0xFFFFFFFFE08F3000..0xFFFFFFFFE08F4000 0x    1 kernel r-- frames 0x   43F  modules
  0xFFFFFFFFE08F4000..0xFFFFFFFFE08F6000 0x    2 kernel r-x frames 0x   440 on  modules
  0xFFFFFFFFE08F6000..0xFFFFFFFFE08F8000 0x    2 kernel r-- frames 0x   442 on  modules
  0xFFFFFFFFE08F8000..0xFFFFFFFFE08F9000 0x    1 kernel rw- frames 0x   444  modules
  0xFFFFFFFFE0FFD000..0xFFFFFFFFE0FFF000 0x    2 kernel rw- uncached write-through frames 0x FEC00 scattered  APIC registers, scratch page
  0xFFFFFFFFE1000000..0xFFFFFFFFE1160000 0x  160 kernel rw- frames 0x   1D4 scattered  kernel heap
  0xFFFFFFFFE5000000..0xFFFFFFFFE5021000 0x   21 kernel rw- uncached write-through frames 0x FED00 scattered  device memory
  0xFFFFFFFFE5021000..0xFFFFFFFFE58A2000 0x  881 kernel rw- write-combining frames 0x FD000 on  device memory
0x   7D runs: 0x  108 user pages, 0x  F31 kernel pages
```

## `sbin/probed` (program 1)

```
Pages of program 0x 1 sbin/probed, space 0x  48A000: from, to, pages, rights, frames (on: one after another), area
  0x          400000..0x          435000 0x   35 user   r-x frames 0x   48B scattered  program (image, MAP_PAGES)
  0x          435000..0x          440000 0x    B user   r-- frames 0x   4C1 on  program (image, MAP_PAGES)
  0x          440000..0x          444000 0x    4 user   rw- frames 0x   4CC on  program (image, MAP_PAGES)
  0x        14BEC000..0x        14BEE000 0x    2 user   rw- frames 0x   B91 scattered  heap
  0x        DF74A000..0x        DF84A000 0x  100 user   rw- frames 0x   4D0 scattered  stack
  0x        DFF00000..0x        DFF01000 0x    1 user   r-x shared frames 0x   162  trampolines
  0xFFFFFFFF80000000..0xFFFFFFFF80100000 0x  100 kernel rwx frames 0x     0 on  top 2GB: low memory (BIOS, video, AP start)
  0xFFFFFFFF80100000..0xFFFFFFFF80117000 0x   17 kernel r-x frames 0x   100 on  top 2GB: QKernel
  0xFFFFFFFF80117000..0xFFFFFFFF8011E000 0x    7 kernel r-- frames 0x   117 on  top 2GB: QKernel
  0xFFFFFFFF8011E000..0xFFFFFFFF801D0000 0x   B2 kernel rw- frames 0x   11E on  top 2GB: QKernel
  0xFFFFFFFF801D0000..0xFFFFFFFF80400000 0x  230 kernel rwx frames 0x   1D0 on  top 2GB: low memory
  0xFFFFFFFFE0001000..0xFFFFFFFFE0005000 0x    4 kernel rw- frames 0x   1D0 on  kernel stacks
  0xFFFFFFFFE0006000..0xFFFFFFFFE000A000 0x    4 kernel rw- frames 0x   1D5 on  kernel stacks
  0xFFFFFFFFE000B000..0xFFFFFFFFE000F000 0x    4 kernel rw- frames 0x   1D9 on  kernel stacks
  0xFFFFFFFFE0010000..0xFFFFFFFFE0014000 0x    4 kernel rw- frames 0x   1DD on  kernel stacks
  0xFFFFFFFFE0015000..0xFFFFFFFFE0019000 0x    4 kernel rw- frames 0x   1E1 on  kernel stacks
  0xFFFFFFFFE001A000..0xFFFFFFFFE001E000 0x    4 kernel rw- frames 0x   481 on  kernel stacks
  0xFFFFFFFFE001F000..0xFFFFFFFFE0021000 0x    2 kernel rw- frames 0x   5D3 on  kernel stacks
  0xFFFFFFFFE0022000..0xFFFFFFFFE0026000 0x    4 kernel rw- frames 0x   5D5 on  kernel stacks
  0xFFFFFFFFE0027000..0xFFFFFFFFE0029000 0x    2 kernel rw- frames 0x   738 on  kernel stacks
  0xFFFFFFFFE002A000..0xFFFFFFFFE002E000 0x    4 kernel rw- frames 0x   73A on  kernel stacks
  0xFFFFFFFFE002F000..0xFFFFFFFFE0033000 0x    4 kernel rw- frames 0x   73E on  kernel stacks
  0xFFFFFFFFE0034000..0xFFFFFFFFE0038000 0x    4 kernel rw- frames 0x   851 on  kernel stacks
  0xFFFFFFFFE0039000..0xFFFFFFFFE003D000 0x    4 kernel rw- frames 0x   96A on  kernel stacks
  0xFFFFFFFFE003E000..0xFFFFFFFFE0042000 0x    4 kernel rw- frames 0x   A7E on  kernel stacks
  0xFFFFFFFFE0800000..0xFFFFFFFFE0801000 0x    1 kernel r-- frames 0x   1E5  modules
  0xFFFFFFFFE0801000..0xFFFFFFFFE0802000 0x    1 kernel r-x frames 0x   1E6  modules
  0xFFFFFFFFE0802000..0xFFFFFFFFE0804000 0x    2 kernel r-- frames 0x   1E7 on  modules
  0xFFFFFFFFE0804000..0xFFFFFFFFE0805000 0x    1 kernel rw- frames 0x   1E9  modules
  0xFFFFFFFFE0805000..0xFFFFFFFFE0807000 0x    2 kernel r-- frames 0x   1EB on  modules
  0xFFFFFFFFE0807000..0xFFFFFFFFE080B000 0x    4 kernel r-x frames 0x   1ED on  modules
  0xFFFFFFFFE080B000..0xFFFFFFFFE080D000 0x    2 kernel r-- frames 0x   1F1 on  modules
  0xFFFFFFFFE080D000..0xFFFFFFFFE0822000 0x   15 kernel rw- frames 0x   1F3 scattered  modules
  0xFFFFFFFFE0822000..0xFFFFFFFFE0825000 0x    3 kernel r-- frames 0x   24F on  modules
  0xFFFFFFFFE0825000..0xFFFFFFFFE0839000 0x   14 kernel r-x frames 0x   252 on  modules
  0xFFFFFFFFE0839000..0xFFFFFFFFE083E000 0x    5 kernel r-- frames 0x   266 on  modules
  0xFFFFFFFFE083E000..0xFFFFFFFFE0847000 0x    9 kernel rw- frames 0x   26B on  modules
  0xFFFFFFFFE0847000..0xFFFFFFFFE0848000 0x    1 kernel r-- frames 0x   274  modules
  0xFFFFFFFFE0848000..0xFFFFFFFFE0849000 0x    1 kernel r-x frames 0x   275  modules
  0xFFFFFFFFE0849000..0xFFFFFFFFE084B000 0x    2 kernel r-- frames 0x   276 on  modules
  0xFFFFFFFFE084B000..0xFFFFFFFFE084C000 0x    1 kernel rw- frames 0x   278  modules
  0xFFFFFFFFE084C000..0xFFFFFFFFE084D000 0x    1 kernel r-- frames 0x   279  modules
  0xFFFFFFFFE084D000..0xFFFFFFFFE084E000 0x    1 kernel r-x frames 0x   27A  modules
  0xFFFFFFFFE084E000..0xFFFFFFFFE0850000 0x    2 kernel r-- frames 0x   27B on  modules
  0xFFFFFFFFE0850000..0xFFFFFFFFE0851000 0x    1 kernel rw- frames 0x   27D  modules
  0xFFFFFFFFE0851000..0xFFFFFFFFE0853000 0x    2 kernel r-- frames 0x   27E on  modules
  0xFFFFFFFFE0853000..0xFFFFFFFFE085A000 0x    7 kernel r-x frames 0x   280 on  modules
  0xFFFFFFFFE085A000..0xFFFFFFFFE085D000 0x    3 kernel r-- frames 0x   287 on  modules
  0xFFFFFFFFE085D000..0xFFFFFFFFE0881000 0x   24 kernel rw- frames 0x   28A on  modules
  0xFFFFFFFFE0881000..0xFFFFFFFFE0882000 0x    1 kernel r-- frames 0x   2BD  modules
  0xFFFFFFFFE0882000..0xFFFFFFFFE0885000 0x    3 kernel r-x frames 0x   2BE on  modules
  0xFFFFFFFFE0885000..0xFFFFFFFFE0887000 0x    2 kernel r-- frames 0x   2C1 on  modules
  0xFFFFFFFFE0887000..0xFFFFFFFFE0888000 0x    1 kernel rw- frames 0x   2C3  modules
  0xFFFFFFFFE0888000..0xFFFFFFFFE0889000 0x    1 kernel r-- frames 0x   2C4  modules
  0xFFFFFFFFE0889000..0xFFFFFFFFE088A000 0x    1 kernel r-x frames 0x   2C5  modules
  0xFFFFFFFFE088A000..0xFFFFFFFFE088C000 0x    2 kernel r-- frames 0x   2C6 on  modules
  0xFFFFFFFFE088C000..0xFFFFFFFFE088D000 0x    1 kernel rw- frames 0x   2C8  modules
  0xFFFFFFFFE088D000..0xFFFFFFFFE088E000 0x    1 kernel r-- frames 0x   2C9  modules
  0xFFFFFFFFE088E000..0xFFFFFFFFE088F000 0x    1 kernel r-x frames 0x   2CA  modules
  0xFFFFFFFFE088F000..0xFFFFFFFFE0891000 0x    2 kernel r-- frames 0x   2CB on  modules
  0xFFFFFFFFE0891000..0xFFFFFFFFE0892000 0x    1 kernel rw- frames 0x   2CD  modules
  0xFFFFFFFFE0892000..0xFFFFFFFFE0893000 0x    1 kernel r-- frames 0x   3D3  modules
  0xFFFFFFFFE0893000..0xFFFFFFFFE0895000 0x    2 kernel r-x frames 0x   3D4 on  modules
  0xFFFFFFFFE0895000..0xFFFFFFFFE0897000 0x    2 kernel r-- frames 0x   3D6 on  modules
  0xFFFFFFFFE0897000..0xFFFFFFFFE0898000 0x    1 kernel rw- frames 0x   3D8  modules
  0xFFFFFFFFE0898000..0xFFFFFFFFE0899000 0x    1 kernel r-- frames 0x   3D9  modules
  0xFFFFFFFFE0899000..0xFFFFFFFFE089A000 0x    1 kernel r-x frames 0x   3DA  modules
  0xFFFFFFFFE089A000..0xFFFFFFFFE089C000 0x    2 kernel r-- frames 0x   3DB on  modules
  0xFFFFFFFFE089C000..0xFFFFFFFFE089D000 0x    1 kernel rw- frames 0x   3DD  modules
  0xFFFFFFFFE089D000..0xFFFFFFFFE089F000 0x    2 kernel r-- frames 0x   3DE on  modules
  0xFFFFFFFFE089F000..0xFFFFFFFFE08AA000 0x    B kernel r-x frames 0x   3E0 on  modules
  0xFFFFFFFFE08AA000..0xFFFFFFFFE08AD000 0x    3 kernel r-- frames 0x   3EB on  modules
  0xFFFFFFFFE08AD000..0xFFFFFFFFE08AE000 0x    1 kernel rw- frames 0x   3EE  modules
  0xFFFFFFFFE08AE000..0xFFFFFFFFE08B0000 0x    2 kernel r-- frames 0x   3F9 on  modules
  0xFFFFFFFFE08B0000..0xFFFFFFFFE08B2000 0x    2 kernel r-x frames 0x   3FB on  modules
  0xFFFFFFFFE08B2000..0xFFFFFFFFE08B4000 0x    2 kernel r-- frames 0x   3FD on  modules
  0xFFFFFFFFE08B4000..0xFFFFFFFFE08B5000 0x    1 kernel rw- frames 0x   3FF  modules
  0xFFFFFFFFE08B5000..0xFFFFFFFFE08B6000 0x    1 kernel r-- frames 0x   400  modules
  0xFFFFFFFFE08B6000..0xFFFFFFFFE08B7000 0x    1 kernel r-x frames 0x   401  modules
  0xFFFFFFFFE08B7000..0xFFFFFFFFE08B9000 0x    2 kernel r-- frames 0x   402 on  modules
  0xFFFFFFFFE08B9000..0xFFFFFFFFE08BA000 0x    1 kernel rw- frames 0x   404  modules
  0xFFFFFFFFE08BA000..0xFFFFFFFFE08BB000 0x    1 kernel r-- frames 0x   405  modules
  0xFFFFFFFFE08BB000..0xFFFFFFFFE08BC000 0x    1 kernel r-x frames 0x   406  modules
  0xFFFFFFFFE08BC000..0xFFFFFFFFE08BE000 0x    2 kernel r-- frames 0x   407 on  modules
  0xFFFFFFFFE08BE000..0xFFFFFFFFE08BF000 0x    1 kernel rw- frames 0x   409  modules
  0xFFFFFFFFE08BF000..0xFFFFFFFFE08C0000 0x    1 kernel r-- frames 0x   40A  modules
  0xFFFFFFFFE08C0000..0xFFFFFFFFE08C1000 0x    1 kernel r-x frames 0x   40B  modules
  0xFFFFFFFFE08C1000..0xFFFFFFFFE08C3000 0x    2 kernel r-- frames 0x   40C on  modules
  0xFFFFFFFFE08C3000..0xFFFFFFFFE08C6000 0x    3 kernel rw- frames 0x   40E on  modules
  0xFFFFFFFFE08C6000..0xFFFFFFFFE08C7000 0x    1 kernel r-- frames 0x   411  modules
  0xFFFFFFFFE08C7000..0xFFFFFFFFE08C8000 0x    1 kernel r-x frames 0x   412  modules
  0xFFFFFFFFE08C8000..0xFFFFFFFFE08CA000 0x    2 kernel r-- frames 0x   413 on  modules
  0xFFFFFFFFE08CA000..0xFFFFFFFFE08CB000 0x    1 kernel rw- frames 0x   415  modules
  0xFFFFFFFFE08CB000..0xFFFFFFFFE08CC000 0x    1 kernel r-- frames 0x   416  modules
  0xFFFFFFFFE08CC000..0xFFFFFFFFE08D3000 0x    7 kernel r-x frames 0x   417 on  modules
  0xFFFFFFFFE08D3000..0xFFFFFFFFE08D5000 0x    2 kernel r-- frames 0x   41E on  modules
  0xFFFFFFFFE08D5000..0xFFFFFFFFE08D6000 0x    1 kernel rw- frames 0x   420  modules
  0xFFFFFFFFE08D6000..0xFFFFFFFFE08D7000 0x    1 kernel r-- frames 0x   421  modules
  0xFFFFFFFFE08D7000..0xFFFFFFFFE08DA000 0x    3 kernel r-x frames 0x   422 on  modules
  0xFFFFFFFFE08DA000..0xFFFFFFFFE08DC000 0x    2 kernel r-- frames 0x   425 on  modules
  0xFFFFFFFFE08DC000..0xFFFFFFFFE08DD000 0x    1 kernel rw- frames 0x   427  modules
  0xFFFFFFFFE08DD000..0xFFFFFFFFE08DE000 0x    1 kernel r-- frames 0x   428  modules
  0xFFFFFFFFE08DE000..0xFFFFFFFFE08DF000 0x    1 kernel r-x frames 0x   429  modules
  0xFFFFFFFFE08DF000..0xFFFFFFFFE08E1000 0x    2 kernel r-- frames 0x   42A on  modules
  0xFFFFFFFFE08E1000..0xFFFFFFFFE08E2000 0x    1 kernel rw- frames 0x   42C  modules
  0xFFFFFFFFE08E2000..0xFFFFFFFFE08E3000 0x    1 kernel r-- frames 0x   42D  modules
  0xFFFFFFFFE08E3000..0xFFFFFFFFE08E4000 0x    1 kernel r-x frames 0x   42E  modules
  0xFFFFFFFFE08E4000..0xFFFFFFFFE08E6000 0x    2 kernel r-- frames 0x   42F on  modules
  0xFFFFFFFFE08E6000..0xFFFFFFFFE08E7000 0x    1 kernel rw- frames 0x   431  modules
  0xFFFFFFFFE08E7000..0xFFFFFFFFE08E8000 0x    1 kernel r-- frames 0x   432  modules
  0xFFFFFFFFE08E8000..0xFFFFFFFFE08EA000 0x    2 kernel r-x frames 0x   433 on  modules
  0xFFFFFFFFE08EA000..0xFFFFFFFFE08EC000 0x    2 kernel r-- frames 0x   435 on  modules
  0xFFFFFFFFE08EC000..0xFFFFFFFFE08ED000 0x    1 kernel rw- frames 0x   437  modules
  0xFFFFFFFFE08ED000..0xFFFFFFFFE08EE000 0x    1 kernel r-- frames 0x   438  modules
  0xFFFFFFFFE08EE000..0xFFFFFFFFE08F0000 0x    2 kernel r-x frames 0x   439 on  modules
  0xFFFFFFFFE08F0000..0xFFFFFFFFE08F2000 0x    2 kernel r-- frames 0x   43B on  modules
  0xFFFFFFFFE08F2000..0xFFFFFFFFE08F3000 0x    1 kernel rw- frames 0x   43D  modules
  0xFFFFFFFFE08F3000..0xFFFFFFFFE08F4000 0x    1 kernel r-- frames 0x   43F  modules
  0xFFFFFFFFE08F4000..0xFFFFFFFFE08F6000 0x    2 kernel r-x frames 0x   440 on  modules
  0xFFFFFFFFE08F6000..0xFFFFFFFFE08F8000 0x    2 kernel r-- frames 0x   442 on  modules
  0xFFFFFFFFE08F8000..0xFFFFFFFFE08F9000 0x    1 kernel rw- frames 0x   444  modules
  0xFFFFFFFFE0FFD000..0xFFFFFFFFE0FFF000 0x    2 kernel rw- uncached write-through frames 0x FEC00 scattered  APIC registers, scratch page
  0xFFFFFFFFE1000000..0xFFFFFFFFE1167000 0x  167 kernel rw- frames 0x   1D4 scattered  kernel heap
  0xFFFFFFFFE5000000..0xFFFFFFFFE5021000 0x   21 kernel rw- uncached write-through frames 0x FED00 scattered  device memory
  0xFFFFFFFFE5021000..0xFFFFFFFFE58A2000 0x  881 kernel rw- write-combining frames 0x FD000 on  device memory
0x   7D runs: 0x  147 user pages, 0x  F38 kernel pages
```
