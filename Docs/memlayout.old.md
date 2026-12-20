# Memory layout (old): two programs' address spaces

The 64-bit image's address spaces as they are before any change to the
kernel's place in them (`KernelAddressSpace.md`), printed by
`data/bin/pages` (the debug call `DEBUG_PAGES`, `qos/abi/syscall.h`) in
QEMU on 2026-12-20: `pages` itself (no argument) and `sbin/probed`
(program 1). One line per run of pages next to each other with the same
flags in one part of the layout: from, to, how many, user or kernel,
rights, flags, the first frame (`on`: the others one after another), the
part of the layout.

What stands out: the first 4MB (low memory and QKernel) and the kernel
area from `0xE0000000` are in every program's space; the low memory
outside QKernel is mapped writable and executable.

## `data/bin/pages` (program 5)

```
Pages of program 0x 5 data/bin/pages, space 0x  96C000: from, to, pages, rights, frames (on: one after another), area
  0x               0..0x          100000 0x  100 kernel rwx frames 0x     0 on  low memory (BIOS, video, AP start)
  0x          100000..0x          116000 0x   16 kernel r-x frames 0x   100 on  QKernel
  0x          116000..0x          11D000 0x    7 kernel r-- frames 0x   116 on  QKernel
  0x          11D000..0x          1CB000 0x   AE kernel rw- frames 0x   11D on  QKernel
  0x          1CB000..0x          400000 0x  235 kernel rwx frames 0x   1CB on  low memory
  0x          400000..0x          404000 0x    4 user   r-x frames 0x   96D scattered  program (image, MAP_PAGES)
  0x          404000..0x          405000 0x    1 user   r-- frames 0x   972  program (image, MAP_PAGES)
  0x          405000..0x          406000 0x    1 user   rw- frames 0x   973  program (image, MAP_PAGES)
  0x        14E4C000..0x        14E4D000 0x    1 user   rw- frames 0x   B91  heap
  0x        DFC86000..0x        DFD86000 0x  100 user   rw- frames 0x   974 scattered  stack
  0x        DFF00000..0x        DFF01000 0x    1 user   r-x shared frames 0x   160  trampolines
  0x        E0001000..0x        E0005000 0x    4 kernel rw- frames 0x   1CB on  kernel stacks
  0x        E0006000..0x        E000A000 0x    4 kernel rw- frames 0x   1D0 on  kernel stacks
  0x        E000B000..0x        E000F000 0x    4 kernel rw- frames 0x   1D4 on  kernel stacks
  0x        E0010000..0x        E0014000 0x    4 kernel rw- frames 0x   1D8 on  kernel stacks
  0x        E0015000..0x        E0019000 0x    4 kernel rw- frames 0x   1DC on  kernel stacks
  0x        E001A000..0x        E001E000 0x    4 kernel rw- frames 0x   47C on  kernel stacks
  0x        E001F000..0x        E0021000 0x    2 kernel rw- frames 0x   5CD on  kernel stacks
  0x        E0022000..0x        E0026000 0x    4 kernel rw- frames 0x   5CF on  kernel stacks
  0x        E0027000..0x        E0029000 0x    2 kernel rw- frames 0x   732 on  kernel stacks
  0x        E002A000..0x        E002E000 0x    4 kernel rw- frames 0x   734 on  kernel stacks
  0x        E002F000..0x        E0033000 0x    4 kernel rw- frames 0x   738 on  kernel stacks
  0x        E0034000..0x        E0038000 0x    4 kernel rw- frames 0x   84A on  kernel stacks
  0x        E0039000..0x        E003D000 0x    4 kernel rw- frames 0x   963 on  kernel stacks
  0x        E003E000..0x        E0042000 0x    4 kernel rw- frames 0x   A76 on  kernel stacks
  0x        E0800000..0x        E0801000 0x    1 kernel r-- frames 0x   1E0  modules
  0x        E0801000..0x        E0802000 0x    1 kernel r-x frames 0x   1E1  modules
  0x        E0802000..0x        E0804000 0x    2 kernel r-- frames 0x   1E2 on  modules
  0x        E0804000..0x        E0805000 0x    1 kernel rw- frames 0x   1E4  modules
  0x        E0805000..0x        E0807000 0x    2 kernel r-- frames 0x   1E6 on  modules
  0x        E0807000..0x        E080B000 0x    4 kernel r-x frames 0x   1E8 on  modules
  0x        E080B000..0x        E080D000 0x    2 kernel r-- frames 0x   1EC on  modules
  0x        E080D000..0x        E0822000 0x   15 kernel rw- frames 0x   1EE scattered  modules
  0x        E0822000..0x        E0825000 0x    3 kernel r-- frames 0x   24A on  modules
  0x        E0825000..0x        E0839000 0x   14 kernel r-x frames 0x   24D on  modules
  0x        E0839000..0x        E083E000 0x    5 kernel r-- frames 0x   261 on  modules
  0x        E083E000..0x        E0847000 0x    9 kernel rw- frames 0x   266 on  modules
  0x        E0847000..0x        E0848000 0x    1 kernel r-- frames 0x   26F  modules
  0x        E0848000..0x        E0849000 0x    1 kernel r-x frames 0x   270  modules
  0x        E0849000..0x        E084B000 0x    2 kernel r-- frames 0x   271 on  modules
  0x        E084B000..0x        E084C000 0x    1 kernel rw- frames 0x   273  modules
  0x        E084C000..0x        E084D000 0x    1 kernel r-- frames 0x   274  modules
  0x        E084D000..0x        E084E000 0x    1 kernel r-x frames 0x   275  modules
  0x        E084E000..0x        E0850000 0x    2 kernel r-- frames 0x   276 on  modules
  0x        E0850000..0x        E0851000 0x    1 kernel rw- frames 0x   278  modules
  0x        E0851000..0x        E0853000 0x    2 kernel r-- frames 0x   279 on  modules
  0x        E0853000..0x        E085A000 0x    7 kernel r-x frames 0x   27B on  modules
  0x        E085A000..0x        E085D000 0x    3 kernel r-- frames 0x   282 on  modules
  0x        E085D000..0x        E0881000 0x   24 kernel rw- frames 0x   285 on  modules
  0x        E0881000..0x        E0882000 0x    1 kernel r-- frames 0x   2B8  modules
  0x        E0882000..0x        E0885000 0x    3 kernel r-x frames 0x   2B9 on  modules
  0x        E0885000..0x        E0887000 0x    2 kernel r-- frames 0x   2BC on  modules
  0x        E0887000..0x        E0888000 0x    1 kernel rw- frames 0x   2BE  modules
  0x        E0888000..0x        E0889000 0x    1 kernel r-- frames 0x   2BF  modules
  0x        E0889000..0x        E088A000 0x    1 kernel r-x frames 0x   2C0  modules
  0x        E088A000..0x        E088C000 0x    2 kernel r-- frames 0x   2C1 on  modules
  0x        E088C000..0x        E088D000 0x    1 kernel rw- frames 0x   2C3  modules
  0x        E088D000..0x        E088E000 0x    1 kernel r-- frames 0x   2C4  modules
  0x        E088E000..0x        E088F000 0x    1 kernel r-x frames 0x   2C5  modules
  0x        E088F000..0x        E0891000 0x    2 kernel r-- frames 0x   2C6 on  modules
  0x        E0891000..0x        E0892000 0x    1 kernel rw- frames 0x   2C8  modules
  0x        E0892000..0x        E0893000 0x    1 kernel r-- frames 0x   3CE  modules
  0x        E0893000..0x        E0895000 0x    2 kernel r-x frames 0x   3CF on  modules
  0x        E0895000..0x        E0897000 0x    2 kernel r-- frames 0x   3D1 on  modules
  0x        E0897000..0x        E0898000 0x    1 kernel rw- frames 0x   3D3  modules
  0x        E0898000..0x        E0899000 0x    1 kernel r-- frames 0x   3D4  modules
  0x        E0899000..0x        E089A000 0x    1 kernel r-x frames 0x   3D5  modules
  0x        E089A000..0x        E089C000 0x    2 kernel r-- frames 0x   3D6 on  modules
  0x        E089C000..0x        E089D000 0x    1 kernel rw- frames 0x   3D8  modules
  0x        E089D000..0x        E089F000 0x    2 kernel r-- frames 0x   3D9 on  modules
  0x        E089F000..0x        E08AA000 0x    B kernel r-x frames 0x   3DB on  modules
  0x        E08AA000..0x        E08AD000 0x    3 kernel r-- frames 0x   3E6 on  modules
  0x        E08AD000..0x        E08AE000 0x    1 kernel rw- frames 0x   3E9  modules
  0x        E08AE000..0x        E08B0000 0x    2 kernel r-- frames 0x   3F4 on  modules
  0x        E08B0000..0x        E08B2000 0x    2 kernel r-x frames 0x   3F6 on  modules
  0x        E08B2000..0x        E08B4000 0x    2 kernel r-- frames 0x   3F8 on  modules
  0x        E08B4000..0x        E08B5000 0x    1 kernel rw- frames 0x   3FA  modules
  0x        E08B5000..0x        E08B6000 0x    1 kernel r-- frames 0x   3FB  modules
  0x        E08B6000..0x        E08B7000 0x    1 kernel r-x frames 0x   3FC  modules
  0x        E08B7000..0x        E08B9000 0x    2 kernel r-- frames 0x   3FD on  modules
  0x        E08B9000..0x        E08BA000 0x    1 kernel rw- frames 0x   3FF  modules
  0x        E08BA000..0x        E08BB000 0x    1 kernel r-- frames 0x   400  modules
  0x        E08BB000..0x        E08BC000 0x    1 kernel r-x frames 0x   401  modules
  0x        E08BC000..0x        E08BE000 0x    2 kernel r-- frames 0x   402 on  modules
  0x        E08BE000..0x        E08BF000 0x    1 kernel rw- frames 0x   404  modules
  0x        E08BF000..0x        E08C0000 0x    1 kernel r-- frames 0x   405  modules
  0x        E08C0000..0x        E08C1000 0x    1 kernel r-x frames 0x   406  modules
  0x        E08C1000..0x        E08C3000 0x    2 kernel r-- frames 0x   407 on  modules
  0x        E08C3000..0x        E08C6000 0x    3 kernel rw- frames 0x   409 on  modules
  0x        E08C6000..0x        E08C7000 0x    1 kernel r-- frames 0x   40C  modules
  0x        E08C7000..0x        E08C8000 0x    1 kernel r-x frames 0x   40D  modules
  0x        E08C8000..0x        E08CA000 0x    2 kernel r-- frames 0x   40E on  modules
  0x        E08CA000..0x        E08CB000 0x    1 kernel rw- frames 0x   410  modules
  0x        E08CB000..0x        E08CC000 0x    1 kernel r-- frames 0x   411  modules
  0x        E08CC000..0x        E08D3000 0x    7 kernel r-x frames 0x   412 on  modules
  0x        E08D3000..0x        E08D5000 0x    2 kernel r-- frames 0x   419 on  modules
  0x        E08D5000..0x        E08D6000 0x    1 kernel rw- frames 0x   41B  modules
  0x        E08D6000..0x        E08D7000 0x    1 kernel r-- frames 0x   41C  modules
  0x        E08D7000..0x        E08DA000 0x    3 kernel r-x frames 0x   41D on  modules
  0x        E08DA000..0x        E08DC000 0x    2 kernel r-- frames 0x   420 on  modules
  0x        E08DC000..0x        E08DD000 0x    1 kernel rw- frames 0x   422  modules
  0x        E08DD000..0x        E08DE000 0x    1 kernel r-- frames 0x   423  modules
  0x        E08DE000..0x        E08DF000 0x    1 kernel r-x frames 0x   424  modules
  0x        E08DF000..0x        E08E1000 0x    2 kernel r-- frames 0x   425 on  modules
  0x        E08E1000..0x        E08E2000 0x    1 kernel rw- frames 0x   427  modules
  0x        E08E2000..0x        E08E3000 0x    1 kernel r-- frames 0x   428  modules
  0x        E08E3000..0x        E08E4000 0x    1 kernel r-x frames 0x   429  modules
  0x        E08E4000..0x        E08E6000 0x    2 kernel r-- frames 0x   42A on  modules
  0x        E08E6000..0x        E08E7000 0x    1 kernel rw- frames 0x   42C  modules
  0x        E08E7000..0x        E08E8000 0x    1 kernel r-- frames 0x   42D  modules
  0x        E08E8000..0x        E08EA000 0x    2 kernel r-x frames 0x   42E on  modules
  0x        E08EA000..0x        E08EC000 0x    2 kernel r-- frames 0x   430 on  modules
  0x        E08EC000..0x        E08ED000 0x    1 kernel rw- frames 0x   432  modules
  0x        E08ED000..0x        E08EE000 0x    1 kernel r-- frames 0x   433  modules
  0x        E08EE000..0x        E08F0000 0x    2 kernel r-x frames 0x   434 on  modules
  0x        E08F0000..0x        E08F2000 0x    2 kernel r-- frames 0x   436 on  modules
  0x        E08F2000..0x        E08F3000 0x    1 kernel rw- frames 0x   438  modules
  0x        E08F3000..0x        E08F4000 0x    1 kernel r-- frames 0x   43A  modules
  0x        E08F4000..0x        E08F6000 0x    2 kernel r-x frames 0x   43B on  modules
  0x        E08F6000..0x        E08F8000 0x    2 kernel r-- frames 0x   43D on  modules
  0x        E08F8000..0x        E08F9000 0x    1 kernel rw- frames 0x   43F  modules
  0x        E0FFD000..0x        E0FFF000 0x    2 kernel rw- uncached write-through frames 0x FEC00 scattered  APIC registers, scratch page
  0x        E1000000..0x        E1160000 0x  160 kernel rw- frames 0x   1CF scattered  kernel heap
  0x        E5000000..0x        E5021000 0x   21 kernel rw- uncached write-through frames 0x FED00 scattered  device memory
  0x        E5021000..0x        E58A2000 0x  881 kernel rw- write-combining frames 0x FD000 on  device memory
0x   7D runs: 0x  108 user pages, 0x  F31 kernel pages
```

## `sbin/probed` (program 1)

```
Pages of program 0x 1 sbin/probed, space 0x  485000: from, to, pages, rights, frames (on: one after another), area
  0x               0..0x          100000 0x  100 kernel rwx frames 0x     0 on  low memory (BIOS, video, AP start)
  0x          100000..0x          116000 0x   16 kernel r-x frames 0x   100 on  QKernel
  0x          116000..0x          11D000 0x    7 kernel r-- frames 0x   116 on  QKernel
  0x          11D000..0x          1CB000 0x   AE kernel rw- frames 0x   11D on  QKernel
  0x          1CB000..0x          400000 0x  235 kernel rwx frames 0x   1CB on  low memory
  0x          400000..0x          435000 0x   35 user   r-x frames 0x   486 scattered  program (image, MAP_PAGES)
  0x          435000..0x          440000 0x    B user   r-- frames 0x   4BC on  program (image, MAP_PAGES)
  0x          440000..0x          444000 0x    4 user   rw- frames 0x   4C7 on  program (image, MAP_PAGES)
  0x        15385000..0x        15388000 0x    3 user   rw- frames 0x   B89 scattered  heap
  0x        DFC02000..0x        DFD02000 0x  100 user   rw- frames 0x   4CB scattered  stack
  0x        DFF00000..0x        DFF01000 0x    1 user   r-x shared frames 0x   160  trampolines
  0x        E0001000..0x        E0005000 0x    4 kernel rw- frames 0x   1CB on  kernel stacks
  0x        E0006000..0x        E000A000 0x    4 kernel rw- frames 0x   1D0 on  kernel stacks
  0x        E000B000..0x        E000F000 0x    4 kernel rw- frames 0x   1D4 on  kernel stacks
  0x        E0010000..0x        E0014000 0x    4 kernel rw- frames 0x   1D8 on  kernel stacks
  0x        E0015000..0x        E0019000 0x    4 kernel rw- frames 0x   1DC on  kernel stacks
  0x        E001A000..0x        E001E000 0x    4 kernel rw- frames 0x   47C on  kernel stacks
  0x        E001F000..0x        E0021000 0x    2 kernel rw- frames 0x   5CD on  kernel stacks
  0x        E0022000..0x        E0026000 0x    4 kernel rw- frames 0x   5CF on  kernel stacks
  0x        E0027000..0x        E0029000 0x    2 kernel rw- frames 0x   732 on  kernel stacks
  0x        E002A000..0x        E002E000 0x    4 kernel rw- frames 0x   734 on  kernel stacks
  0x        E002F000..0x        E0033000 0x    4 kernel rw- frames 0x   738 on  kernel stacks
  0x        E0034000..0x        E0038000 0x    4 kernel rw- frames 0x   84A on  kernel stacks
  0x        E0039000..0x        E003D000 0x    4 kernel rw- frames 0x   963 on  kernel stacks
  0x        E003E000..0x        E0042000 0x    4 kernel rw- frames 0x   A76 on  kernel stacks
  0x        E0043000..0x        E0045000 0x    2 kernel rw- frames 0x   BA5 on  kernel stacks
  0x        E0046000..0x        E004A000 0x    4 kernel rw- frames 0x   BA7 on  kernel stacks
  0x        E004B000..0x        E004D000 0x    2 kernel rw- frames 0x   CC8 on  kernel stacks
  0x        E004E000..0x        E0052000 0x    4 kernel rw- frames 0x   CCA on  kernel stacks
  0x        E0053000..0x        E0055000 0x    2 kernel rw- frames 0x   E13 on  kernel stacks
  0x        E0056000..0x        E005A000 0x    4 kernel rw- frames 0x   E15 on  kernel stacks
  0x        E005B000..0x        E005D000 0x    2 kernel rw- frames 0x   F28 on  kernel stacks
  0x        E005E000..0x        E0062000 0x    4 kernel rw- frames 0x   F2A on  kernel stacks
  0x        E0063000..0x        E0065000 0x    2 kernel rw- frames 0x  14C0 on  kernel stacks
  0x        E0066000..0x        E006A000 0x    4 kernel rw- frames 0x  14C2 on  kernel stacks
  0x        E0800000..0x        E0801000 0x    1 kernel r-- frames 0x   1E0  modules
  0x        E0801000..0x        E0802000 0x    1 kernel r-x frames 0x   1E1  modules
  0x        E0802000..0x        E0804000 0x    2 kernel r-- frames 0x   1E2 on  modules
  0x        E0804000..0x        E0805000 0x    1 kernel rw- frames 0x   1E4  modules
  0x        E0805000..0x        E0807000 0x    2 kernel r-- frames 0x   1E6 on  modules
  0x        E0807000..0x        E080B000 0x    4 kernel r-x frames 0x   1E8 on  modules
  0x        E080B000..0x        E080D000 0x    2 kernel r-- frames 0x   1EC on  modules
  0x        E080D000..0x        E0822000 0x   15 kernel rw- frames 0x   1EE scattered  modules
  0x        E0822000..0x        E0825000 0x    3 kernel r-- frames 0x   24A on  modules
  0x        E0825000..0x        E0839000 0x   14 kernel r-x frames 0x   24D on  modules
  0x        E0839000..0x        E083E000 0x    5 kernel r-- frames 0x   261 on  modules
  0x        E083E000..0x        E0847000 0x    9 kernel rw- frames 0x   266 on  modules
  0x        E0847000..0x        E0848000 0x    1 kernel r-- frames 0x   26F  modules
  0x        E0848000..0x        E0849000 0x    1 kernel r-x frames 0x   270  modules
  0x        E0849000..0x        E084B000 0x    2 kernel r-- frames 0x   271 on  modules
  0x        E084B000..0x        E084C000 0x    1 kernel rw- frames 0x   273  modules
  0x        E084C000..0x        E084D000 0x    1 kernel r-- frames 0x   274  modules
  0x        E084D000..0x        E084E000 0x    1 kernel r-x frames 0x   275  modules
  0x        E084E000..0x        E0850000 0x    2 kernel r-- frames 0x   276 on  modules
  0x        E0850000..0x        E0851000 0x    1 kernel rw- frames 0x   278  modules
  0x        E0851000..0x        E0853000 0x    2 kernel r-- frames 0x   279 on  modules
  0x        E0853000..0x        E085A000 0x    7 kernel r-x frames 0x   27B on  modules
  0x        E085A000..0x        E085D000 0x    3 kernel r-- frames 0x   282 on  modules
  0x        E085D000..0x        E0881000 0x   24 kernel rw- frames 0x   285 on  modules
  0x        E0881000..0x        E0882000 0x    1 kernel r-- frames 0x   2B8  modules
  0x        E0882000..0x        E0885000 0x    3 kernel r-x frames 0x   2B9 on  modules
  0x        E0885000..0x        E0887000 0x    2 kernel r-- frames 0x   2BC on  modules
  0x        E0887000..0x        E0888000 0x    1 kernel rw- frames 0x   2BE  modules
  0x        E0888000..0x        E0889000 0x    1 kernel r-- frames 0x   2BF  modules
  0x        E0889000..0x        E088A000 0x    1 kernel r-x frames 0x   2C0  modules
  0x        E088A000..0x        E088C000 0x    2 kernel r-- frames 0x   2C1 on  modules
  0x        E088C000..0x        E088D000 0x    1 kernel rw- frames 0x   2C3  modules
  0x        E088D000..0x        E088E000 0x    1 kernel r-- frames 0x   2C4  modules
  0x        E088E000..0x        E088F000 0x    1 kernel r-x frames 0x   2C5  modules
  0x        E088F000..0x        E0891000 0x    2 kernel r-- frames 0x   2C6 on  modules
  0x        E0891000..0x        E0892000 0x    1 kernel rw- frames 0x   2C8  modules
  0x        E0892000..0x        E0893000 0x    1 kernel r-- frames 0x   3CE  modules
  0x        E0893000..0x        E0895000 0x    2 kernel r-x frames 0x   3CF on  modules
  0x        E0895000..0x        E0897000 0x    2 kernel r-- frames 0x   3D1 on  modules
  0x        E0897000..0x        E0898000 0x    1 kernel rw- frames 0x   3D3  modules
  0x        E0898000..0x        E0899000 0x    1 kernel r-- frames 0x   3D4  modules
  0x        E0899000..0x        E089A000 0x    1 kernel r-x frames 0x   3D5  modules
  0x        E089A000..0x        E089C000 0x    2 kernel r-- frames 0x   3D6 on  modules
  0x        E089C000..0x        E089D000 0x    1 kernel rw- frames 0x   3D8  modules
  0x        E089D000..0x        E089F000 0x    2 kernel r-- frames 0x   3D9 on  modules
  0x        E089F000..0x        E08AA000 0x    B kernel r-x frames 0x   3DB on  modules
  0x        E08AA000..0x        E08AD000 0x    3 kernel r-- frames 0x   3E6 on  modules
  0x        E08AD000..0x        E08AE000 0x    1 kernel rw- frames 0x   3E9  modules
  0x        E08AE000..0x        E08B0000 0x    2 kernel r-- frames 0x   3F4 on  modules
  0x        E08B0000..0x        E08B2000 0x    2 kernel r-x frames 0x   3F6 on  modules
  0x        E08B2000..0x        E08B4000 0x    2 kernel r-- frames 0x   3F8 on  modules
  0x        E08B4000..0x        E08B5000 0x    1 kernel rw- frames 0x   3FA  modules
  0x        E08B5000..0x        E08B6000 0x    1 kernel r-- frames 0x   3FB  modules
  0x        E08B6000..0x        E08B7000 0x    1 kernel r-x frames 0x   3FC  modules
  0x        E08B7000..0x        E08B9000 0x    2 kernel r-- frames 0x   3FD on  modules
  0x        E08B9000..0x        E08BA000 0x    1 kernel rw- frames 0x   3FF  modules
  0x        E08BA000..0x        E08BB000 0x    1 kernel r-- frames 0x   400  modules
  0x        E08BB000..0x        E08BC000 0x    1 kernel r-x frames 0x   401  modules
  0x        E08BC000..0x        E08BE000 0x    2 kernel r-- frames 0x   402 on  modules
  0x        E08BE000..0x        E08BF000 0x    1 kernel rw- frames 0x   404  modules
  0x        E08BF000..0x        E08C0000 0x    1 kernel r-- frames 0x   405  modules
  0x        E08C0000..0x        E08C1000 0x    1 kernel r-x frames 0x   406  modules
  0x        E08C1000..0x        E08C3000 0x    2 kernel r-- frames 0x   407 on  modules
  0x        E08C3000..0x        E08C6000 0x    3 kernel rw- frames 0x   409 on  modules
  0x        E08C6000..0x        E08C7000 0x    1 kernel r-- frames 0x   40C  modules
  0x        E08C7000..0x        E08C8000 0x    1 kernel r-x frames 0x   40D  modules
  0x        E08C8000..0x        E08CA000 0x    2 kernel r-- frames 0x   40E on  modules
  0x        E08CA000..0x        E08CB000 0x    1 kernel rw- frames 0x   410  modules
  0x        E08CB000..0x        E08CC000 0x    1 kernel r-- frames 0x   411  modules
  0x        E08CC000..0x        E08D3000 0x    7 kernel r-x frames 0x   412 on  modules
  0x        E08D3000..0x        E08D5000 0x    2 kernel r-- frames 0x   419 on  modules
  0x        E08D5000..0x        E08D6000 0x    1 kernel rw- frames 0x   41B  modules
  0x        E08D6000..0x        E08D7000 0x    1 kernel r-- frames 0x   41C  modules
  0x        E08D7000..0x        E08DA000 0x    3 kernel r-x frames 0x   41D on  modules
  0x        E08DA000..0x        E08DC000 0x    2 kernel r-- frames 0x   420 on  modules
  0x        E08DC000..0x        E08DD000 0x    1 kernel rw- frames 0x   422  modules
  0x        E08DD000..0x        E08DE000 0x    1 kernel r-- frames 0x   423  modules
  0x        E08DE000..0x        E08DF000 0x    1 kernel r-x frames 0x   424  modules
  0x        E08DF000..0x        E08E1000 0x    2 kernel r-- frames 0x   425 on  modules
  0x        E08E1000..0x        E08E2000 0x    1 kernel rw- frames 0x   427  modules
  0x        E08E2000..0x        E08E3000 0x    1 kernel r-- frames 0x   428  modules
  0x        E08E3000..0x        E08E4000 0x    1 kernel r-x frames 0x   429  modules
  0x        E08E4000..0x        E08E6000 0x    2 kernel r-- frames 0x   42A on  modules
  0x        E08E6000..0x        E08E7000 0x    1 kernel rw- frames 0x   42C  modules
  0x        E08E7000..0x        E08E8000 0x    1 kernel r-- frames 0x   42D  modules
  0x        E08E8000..0x        E08EA000 0x    2 kernel r-x frames 0x   42E on  modules
  0x        E08EA000..0x        E08EC000 0x    2 kernel r-- frames 0x   430 on  modules
  0x        E08EC000..0x        E08ED000 0x    1 kernel rw- frames 0x   432  modules
  0x        E08ED000..0x        E08EE000 0x    1 kernel r-- frames 0x   433  modules
  0x        E08EE000..0x        E08F0000 0x    2 kernel r-x frames 0x   434 on  modules
  0x        E08F0000..0x        E08F2000 0x    2 kernel r-- frames 0x   436 on  modules
  0x        E08F2000..0x        E08F3000 0x    1 kernel rw- frames 0x   438  modules
  0x        E08F3000..0x        E08F4000 0x    1 kernel r-- frames 0x   43A  modules
  0x        E08F4000..0x        E08F6000 0x    2 kernel r-x frames 0x   43B on  modules
  0x        E08F6000..0x        E08F8000 0x    2 kernel r-- frames 0x   43D on  modules
  0x        E08F8000..0x        E08F9000 0x    1 kernel rw- frames 0x   43F  modules
  0x        E0FFD000..0x        E0FFF000 0x    2 kernel rw- uncached write-through frames 0x FEC00 scattered  APIC registers, scratch page
  0x        E1000000..0x        E116F000 0x  16F kernel rw- frames 0x   1CF scattered  kernel heap
  0x        E5000000..0x        E5021000 0x   21 kernel rw- uncached write-through frames 0x FED00 scattered  device memory
  0x        E5021000..0x        E58A2000 0x  881 kernel rw- write-combining frames 0x FD000 on  device memory
0x   87 runs: 0x  148 user pages, 0x  F5E kernel pages
```
