# picolibc in QOS

The C library of user programs: [picolibc](https://github.com/picolibc/picolibc)
1.8.12 (BSD and similar licenses, `COPYING.picolibc`), trimmed to what QOS
builds: its Meson build (`meson.build`, `meson_options.txt`, the three
scripts in `scripts/` it runs), `libc/` and `libm/` with only the `x86`
machine code, `libos/` without the Linux and semihosting parts,
`empty-libs/`; without the CMake files, the tests, `picocrt` and the
documentation. Nothing in it is changed.

`build_picolibc` (tools/build_lib.sh) builds it with Meson into
`Output/picolibc-build` and installs it as a sysroot,
`Output/picolibc/usr/{include,lib/libc.a}`; programs are compiled with
`--sysroot=Output/picolibc` (cmake/qos-toolchain.cmake, tools/cxxflags.sh),
so its headers are the C headers, after libstdc++'s.

Configured single-threaded without thread-local storage (`errno` a plain
global), `malloc` on `sbrk`, open files flushed at exit (`fflush(NULL)`
works), stdin/stdout/stderr left to the system, `long long` in printf and
scanf. What it needs from the system (those three, the POSIX calls `open`,
`read`, `write`, `lseek`, `close`, `sbrk`, `_exit`, ...) is libposix
(Src/user/compat/posix); what isn't there is a link error, not a stub
(`os-fallback` puts picolibc's stubs into a library programs don't link).
