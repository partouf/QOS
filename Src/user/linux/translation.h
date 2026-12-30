// Between Linux's numbers (i386) and those of QOS's C library (picolibc,
// which has newlib's): errors, flags, clocks
#pragma once

#include <cstdint>
#include <ctime>

namespace linux_layer::translation {

// Linux's number for an errno of QOS's C library; EIO for one it hasn't
std::int32_t linux_error(int error);

// What a POSIX function returned, as a Linux system call returns it: minus
// Linux's error number (from errno) for -1
std::int32_t result_of(std::int32_t returned);

// O_PATH: the place, not what is in it (no right to read needed)
bool is_only_path(std::uint32_t linux_flags);

// open's flags
int open_flags(std::uint32_t linux_flags);

// And back, for what fcntl(F_GETFL) gives
std::uint32_t linux_open_flags(int flags);

// A directory descriptor, or Linux's "the working directory" (-100)
int directory(std::uint32_t linux_descriptor);

// The *at functions' flags (AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH; the rest
// has no meaning here)
int at_flags(std::uint32_t linux_flags);

// A clock; false for one QOS hasn't
bool clock(std::uint32_t linux_clock, clockid_t &clock);

} // namespace linux_layer::translation
