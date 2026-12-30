# Faster code for particular processors, and packages of it

Draft (2026-12-30): nothing here is built, but for "Already chosen at run
time". The choices are at the end.

## What there is to gain

Measured on an i7-8700K (times in ms, less is better; zlib and Lua from the
ports' sources, on Linux):

| compiled with | inflate | deflate | zlib's crc32 | Lua, numbers | Lua, strings |
|---|---|---|---|---|---|
| `-Os`, any x86-64 (now) | 95 | 1094 | 12 | 419 | 211 |
| `-O2`, any x86-64 | 87 | 1052 | 12 | 402 | 172 |
| `-O2`, x86-64-v2 | 89 | 1059 | 12 | 383 | 184 |
| `-O2`, btver1 (the E-350) | 94 | 1053 | 12 | 392 | 186 |
| `-O3`, x86-64-v3 (AVX2) | 87 | 1037 | 6 | 409 | 186 |

So **telling the compiler which processor it is gives ordinary code a few
percent at most**; `-O2` instead of `-Os` gives as much or more, on every
processor (`xz`: 7 times as fast). Much is gained only where
code is written for an instruction:

| | any x86-64 | with the instruction or the right way |
|---|---|---|
| CRC-32C of 4KB (ext4) | 3.5 us by tables | 0.4 us (SSE4.2) |
| `memcpy` in QKernel and modules, 24 bytes | 9.2 ns (before) | 3.6 ns (needs no special processor) |
| `memcpy` in programs (picolibc's), 24 bytes / 4KB | 20 / 150 ns | 3.6 / 38 ns (QKernel's) |

Not measured: OpenSSL, which is built without its assembly (`no-asm`), and
libjpeg-turbo without SIMD. Both have code for many processors and choose
at run time themselves.

## Which processors

| level | what it adds | runs on |
|---|---|---|
| `x86-64` | SSE2 | every one |
| `btver1` | SSSE3, SSE4a, POPCNT, LZCNT | the E-350 |
| `x86-64-v2` | SSE4.2, POPCNT, SSSE3 | Intel since 2008, AMD since 2011; not the E-350 (no SSE4.1/4.2) |
| `x86-64-v3` | AVX2, BMI | **not on QOS now**: AVX is off, `qos::fpu` keeps 512 bytes with `FXSAVE`. It needs `CR4.OSXSAVE`, `XSAVE` and more room per task: a change to the kernel |

`btver1` and `v2` don't contain each other: what a variant needs is a list
of CPUID features, not a number.

## Already chosen at run time

- `Src/modules/fs/ext4/ext4_checksums.cpp`: the `crc32` instruction if CPUID
  has it, else tables.
- Ring 0 has no SSE, so there is little else to tune in QKernel and modules.
  One candidate: `rep movsb` where CPUID says it is fast (ERMS).

## Ways to have tuned code

1. **Chosen at run time, inside the program or library.** One package, right
   on every machine, also when a disk moves to another one. Only for code
   written for it (`memcpy`, checksums, cryptography, codecs). For OpenSSL
   and libjpeg-turbo it means building what they have already. `ifunc`, the
   usual way in C libraries, isn't supported by QKernel's linker; a function
   pointer set at the start of the program does the same.
2. **Variants of a package**, made with `QOS_CPU=NAME`, which exists for
   `e350` and would get `v2`. For any program without changing it, but it
   gains only a few percent for most.

They go together: 1 for the few hot functions, 2 for a package where
measuring shows it pays.

## Variants on BinDist

What is given: one product per package; a version holds several files,
which `pkg` finds **by name**, ignoring names it doesn't know; all files of a
version are uploaded together (the hosted service takes none later). The
manifest is signed and lists every file with its SHA-256, so each variant
needs a manifest of its own.

| | A. more files in the same version | B. a product per variant | C. one archive with every variant |
|---|---|---|---|
| on BinDist | `manifest.json`, `.sig`, archive as now; besides `manifest-v2.json`, `.sig`, `NAME-VERSION-v2.tar.gz` | `curl` and `curl-v2` (`product-suffix` exists) | nothing new |
| in the archive | the variant | the variant | `lib/libcrypto.so`, `lib/v2/libcrypto.so`, ... |
| who chooses | `pkg`, by CPUID | `pkg`, by CPUID; without such a product the plain one | QKernel's library search, at each start |
| old `pkg` | sees the plain one | must not list the `-v2` products: they need another tag than `x86_64` | works, with an old QKernel too: the plain one |
| a variant added later | a new revision of the package | at any time, but versions can differ between the two | a new revision |
| download and disk | one variant | one variant | all of them |
| a disk moved to another machine | the wrong variant (below) | the same | right by itself |
| changes | `pkg`, `pkg_publish.py` | `pkg` (a fallback per package), `pkg_publish.py` | QKernel's `search.cpp`; only libraries, not programs |

In A and B the manifest gets a field besides `arch`, which stays `x86_64`:

    "cpu": {"name": "v2", "needs": ["sse4.2", "popcnt"]}

`pkg` would read CPUID, take the variant whose `needs` are all there (the
packager's order if several are), and write its name in the installed
record; `pkg info` shows it. A line `cpu NAME` in `bindist.conf` would force
one (`cpu none`: always the plain one), for a disk used in several machines.

## A program on a processor it isn't made for

Today it ends with an invalid opcode exception, wherever the first such
instruction is. It can happen as soon as there are variants (a disk moved,
QEMU with another `CPU=`). Three ways, from little to much:

- nothing in QKernel: `pkg verify` says "made for v2, this processor has no
  sse4.2", `pkg install --reinstall` puts it right;
- `pkg`'s packages are checked once at boot by a program;
- QKernel refuses to load it and says why, from the note the linker writes
  into the file (`-z x86-64-v2`: `.note.gnu.property`). A change to the
  loader; that note knows only the levels, not `btver1`.

`pkg` itself, and what is needed to repair a system (`sh`, `sshd`, `update`,
`libcurl`, `libcrypto`), would have to stay plain, or choose at run time.

## Steps

Each is useful without the ones after it.

1. `memcpy`, `memset`, `memcmp` of programs: as QKernel's, with SSE2's 16
   bytes at a time (every x86-64 has it). Every program and the ports are
   linked again, their packages get a new revision.
2. `-O2` for packages that calculate much (`zlib`, `lua`, `libcrypto`, ...), each
   measured on QOS first: their size grows.
3. OpenSSL with its assembly, libjpeg-turbo with SIMD, chosen at run time.
4. `QOS_CPU=v2` next to `e350`, and a package or two measured with it on QOS.
   **If it gains little here, it ends here.**
5. The manifest's `cpu`, `pkg_publish.py` making a version from several staged
   trees, `pkg` choosing; the mock and the host tests with two variants, one
   the machine can't run.
6. What happens on the wrong processor.

## Open choices

- Whether variants are wanted at all, or only steps 1 to 3.
- A, B or C.
- Which variants: `v2`, `btver1`, both.
- The wrong processor: `pkg verify`, a check at boot, or QKernel.
- Whether AVX is ever switched on (then `v3`).
