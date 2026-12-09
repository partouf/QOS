// QOS: picolibc's <poll.h> uses __size_t without including what defines it
// (sys/_types.h); this does first. It also declares poll without C linkage,
// so C++ (libposix itself) would name it as a C++ function: here it is C.
// poll is libposix's (Src/user/compat/posix/readiness.cpp).
#include <sys/_types.h>
#include <sys/cdefs.h>

_BEGIN_STD_C
#include_next <poll.h>
_END_STD_C
