# libstdc++ target headers for picolibc

The gcc that builds QOS is configured for x86_64 Linux with glibc: a few of
libstdc++'s target headers (`include/c++/16.2.0/x86_64-linux-gnu/32/bits/`)
use glibc (`<features.h>`, `__locale_t`, `<libintl.h>`, glibc's ctype
masks). These are the versions gcc installs for a newlib-like C library
such as picolibc, unchanged from gcc 16.2.0's `libstdc++-v3/config/`:

| File | From |
|---|---|
| `bits/c++locale.h` | `locale/generic/c_locale.h` |
| `bits/messages_members.h`, `bits/time_members.h` | `locale/generic/` |
| `bits/ctype_base.h`, `bits/ctype_inline.h`, `bits/os_defines.h` | `os/newlib/` |
| `bits/error_constants.h` | `os/generic/` |

GPL 3 (`COPYING3`) with the GCC Runtime Library Exception (`COPYING.RUNTIME`),
like the rest of libstdc++. Programs find them ahead of gcc's own (the standard
include directories of cmake/qos-toolchain.cmake, `PROGRAM_INCLUDES` in
tools/build_lib.sh), after Src/user/include, which adjusts `bits/c++config.h`
and picks the single-threaded `bits/gthr-default.h`.
