# picolibc in QOS

The C library of user programs: [picolibc](https://github.com/picolibc/picolibc)
1.8.12 (BSD and similar licenses, `COPYING.picolibc`), trimmed to what QOS
builds: its Meson build (`meson.build`, `meson_options.txt`, the three
scripts in `scripts/` it runs), `libc/` and `libm/` with only the `x86`
machine code, `libos/` without the Linux and semihosting parts,
`empty-libs/`; without the CMake files, the tests, `picocrt` and the
documentation. Changed in it:

- `libc/string/strtok_r.c`: `strsep` returns the empty last field, as BSD's
  and glibc's do (it lost a passwd line's empty shell).
- `libc/stdio/fputwc.c`, `fgetwc.c`: wide characters are written to and
  read from a file in the locale's encoding (they were written as the four
  bytes of a `wchar_t`), only a string (`swprintf`, `swscanf`) holds them as
  they are; a character that can't be converted is `EILSEQ`, and `fgetwc`
  sets the stream's end and error flags, as `fgetc` does.
- `libc/locale/locale_names.c`: `setlocale(LC_ALL, "")` chooses `C.UTF-8`
  (it was `C`, which programs start in).
- `meson.build`: no `-fno-stack-protector` among the common options, which
  came after the cross file's flags. QOS builds picolibc with
  `-fstack-protector-strong -mstack-protector-guard=global` (the cross file
  of `build_picolibc`), as it builds programs: the canary is the runtime's,
  set by crt0 before any picolibc code runs, and so is `__stack_chk_fail`
  (picolibc's `libc/ssp` versions stay unused).
- `libc/stdlib/qos-malloc.c` in place of picolibc's malloc (`malloc.c`,
  `free.c`, `realloc.c`, `memalign.c` and the rest of `malloc_srcs_stdlib`
  in `libc/stdlib/meson.build`, which are no longer built): picolibc's
  walks one list of all free blocks in `malloc` and in `free`, so with a
  large heap (NetSurf's, hundreds of MB) every call took tens of
  microseconds. QOS's is TLSF, a two-level segregated fit: free blocks in
  lists by size, a bitmap per level, so each call takes the same few steps
  whatever the heap holds (0.16 us per `free` and `malloc` with 50000 live
  blocks, where picolibc's took 73 us). On `sbrk`, under the C library's
  lock; nothing is given back. Its host test is
  `tools/tests/malloc_test.cpp`.

`build_picolibc` (tools/build_lib.sh) builds it with Meson into
`Output/picolibc-build` and installs it as a sysroot,
`Output/picolibc/usr/{include,lib/libc.a}`; programs are compiled with
`--sysroot=Output/picolibc` (cmake/qos-toolchain.cmake, tools/cxxflags.sh),
so its headers are the C headers, after libstdc++'s.

Configured single-threaded without thread-local storage (`errno` a plain
global), `malloc` on `sbrk`, open files flushed at exit (`fflush(NULL)`
works), stdin/stdout/stderr left to the system, `long long` in printf and
scanf, multibyte support (UTF-8). What it needs from the system (those three, the POSIX calls `open`,
`read`, `write`, `lseek`, `close`, `sbrk`, `_exit`, ...) is libposix
(Src/user/compat/posix); what isn't there is a link error, not a stub
(`os-fallback` puts picolibc's stubs into a library programs don't link).
