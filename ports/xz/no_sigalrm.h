/* xz on QOS (ports/xz/qos.cmake): QOS delivers no timer signals, so
   alarm() would never fire. Without SIGALRM, xz's progress display polls
   the clock instead (src/xz/message.c). Included first in each file of the
   xz program: their own <signal.h> later finds the guard set. */
#include <signal.h>
#undef SIGALRM
