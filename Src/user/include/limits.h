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
