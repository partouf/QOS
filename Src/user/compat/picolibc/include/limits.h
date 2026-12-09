// QOS: picolibc's <limits.h> (through GCC's), with SSIZE_MAX usable in #if
// as POSIX requires: picolibc defines it with a cast ((__ssize_t)...),
// which the preprocessor can't evaluate (curl's "#if INT_MAX < SSIZE_MAX").
// ssize_t is size_t made signed, as wide as ptrdiff_t on every GCC target
// QOS has, so __PTRDIFF_MAX__ (a plain number) is the same value.
#include_next <limits.h>

#ifdef SSIZE_MAX
#undef SSIZE_MAX
#define SSIZE_MAX __PTRDIFF_MAX__
#endif

// long long's limits, which C++11 (as C99) has in <limits.h> too: GCC's
// <limits.h> defines them only for C99 and picolibc's leaves them to GCC's
// (libstdc++'s <climits> adds them, but C headers included from C++, such
// as Lua's luaconf.h, include <limits.h>)
#ifndef LLONG_MAX
#define LLONG_MAX __LONG_LONG_MAX__
#define LLONG_MIN (-LLONG_MAX - 1LL)
#define ULLONG_MAX (LLONG_MAX * 2ULL + 1ULL)
#endif
