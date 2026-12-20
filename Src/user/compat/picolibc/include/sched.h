// QOS: picolibc's <sched.h> declares sched_yield and the rest without C
// linkage, so C++ (libposix itself) would name them as C++ functions:
// here they are C. sched_yield is libposix's (Src/user/compat/posix/process/process.cpp).
#include <sys/cdefs.h>

_BEGIN_STD_C
#include_next <sched.h>

// picolibc declares it only with threads or priority scheduling, which
// QOS builds it without; libposix has it all the same
int sched_yield(void);

// No scheduling policies or priorities to choose between: both 0
int sched_get_priority_min(int policy);
int sched_get_priority_max(int policy);
_END_STD_C
