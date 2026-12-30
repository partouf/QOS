# AVX

Built (2026-12-30), 64-bit only: programs can use AVX, AVX2, FMA and what else
needs the `YMM` registers. QKernel, the modules and `bin/linux` themselves use
none of it.

## The choices (the user's)

- **Every program, on every core, where the processor has it.** No setting, no
  permission: a program sees it in CPUID, as elsewhere.
- **Not in `bin/linux` itself**, for now; the programs it runs may.
- **No AVX-512 yet, but it will come**: nothing assumes the size of what is kept.

## How it works

AVX makes `XMM0`..`15` twice as wide (`YMM`). `FXSAVE` keeps the lower halves
only, so it isn't enough: programs would get each other's upper halves.

| where | what |
|---|---|
| `qos::fpu::init` (every processor) | if CPUID has `XSAVE` and AVX: `CR4.OSXSAVE`, then `XCR0` = 7 (x87, SSE, AVX). CPUID leaf 13 then says how large a saved state is (832 bytes) |
| `make_state` | a task's place on a shared core gets a state of that size, aligned to 64, when it is first used; it stays with the place |
| `save`, `restore` | `XSAVE64`, `XRSTOR64` when a shared core switches tasks |
| `clean` | at the start of every program and thread: every part as after a reset, so nothing is left of what ran there before |
| `qos::runtime::floating_point` (`room`, `save`, `restore`) | the same for programs: all that is on in `XCR0`. `fork` (`copy_program.cpp`) loads them in the copy |
| `bin/linux`, a signal's handler (`process::deliver`) | the same around the handler: it may change every register, the system call it comes in keeps them |
| `bin/linux`, every system call | still `FXSAVE64`: its own code is SSE only, which leaves the upper halves alone. The build refuses a `bin/linux` with an AVX instruction in it |

System calls, module calls and interrupts need nothing: ring 0 touches none of
these registers (the build checks that too).

A processor without AVX (the E-350) runs `FXSAVE` as before.

## What it gains

i7-8700K, node's OpenSSL, blocks of 16KB, GB/s:

| | QOS (QEMU) without | with | Linux with |
|---|---|---|---|
| ChaCha20-Poly1305 | 1.14 | 2.16 | 2.19 |
| AES-256-GCM | 2.52 | 3.45 | 3.48 |
| SHA-256 | 0.48 | 0.57 | 0.57 |

Video gains little (H.264 1080p to 720p on Linux: 8.45 s without, 8.31 with).
QOS's own programs gain nothing by themselves: they are compiled for any
x86-64 (`CpuVariants.md`). A task switch takes about 185 cycles for these
registers instead of 120. `XSAVEOPT` would not be faster (180).

## Tests

- `data/test/fputest`: all of it for threads on a shared core and on cores of
  their own, clean at the start of a program and a thread.
- `bin/linux data/test/linux_avx` (`Src/user/linux/tests/avx.c`; 42 is well, 77
  no AVX): system calls, signal handlers, `fork`, threads.
- Run with 6 and 2 processors, without AVX (`CPU=host,-avx`) and without `XSAVE`
  (`CPU=host,-xsave`, as the E-350). Both fail, as they should, with a QKernel
  that keeps only the lower halves; `linux_avx` with the `bin/linux` of before.
- node, Ubuntu's `openssl` and `ffmpeg`: results as on Linux, `ffmpeg`'s 90
  frames bit for bit.
- Not tested: a real machine with AVX, 32-bit.

## AVX-512, when it comes

- `WANTED` in `fpu.cpp` gets the three parts 5 to 7 (`0xE0`), where the processor
  has them; the size (about 2.7KB) and the programs' side follow by themselves.
- `switch_on_parts` refuses unless all of `WANTED` is there: it has to become
  AVX, and AVX-512 if there.
- QEMU can't emulate it and none of the test machines has it.
- `bin/linux`'s entry: its SSE code leaves the wider registers alone too.
