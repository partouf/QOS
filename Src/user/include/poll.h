// QOS: picolibc's <poll.h> uses __size_t without including what defines it
// (sys/_types.h); this does first. poll is libposix's
// (Src/user/posix/readiness.cpp).
#include <sys/_types.h>
#include_next <poll.h>
