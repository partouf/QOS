// QOS: picolibc's <setjmp.h>, plus BSD's _setjmp and _longjmp, which leave
// the signal mask alone: QOS has none, so they are setjmp and longjmp
// (Lua's error handling uses them where it takes the system for POSIX)
#include_next <setjmp.h>

#ifndef _setjmp
#define _setjmp setjmp
#endif
#ifndef _longjmp
#define _longjmp longjmp
#endif
