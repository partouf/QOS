// LLVM on QOS (ports/llvm): libstdc++'s configuration as QOS's programs
// have it (Src/user/runtime/include/bits/c++config.h), with gthreads: LLVM
// names std::mutex, std::recursive_mutex, std::shared_mutex and
// std::condition_variable even when it is built without threads. They are
// libstdc++'s POSIX ones (gthr-default.h here), on libposix's pthread
// functions, without glibc's additions libposix doesn't have (the clock
// variants of the waits, timed read-write locks: std::shared_mutex then
// works with a mutex and a condition; Linux's futex: std::future waits on
// a condition too).
#include_next <bits/c++config.h>

#ifndef _GLIBCXX_HAS_GTHREADS
#define _GLIBCXX_HAS_GTHREADS 1
#endif
#undef _GLIBCXX_USE_PTHREAD_COND_CLOCKWAIT
#undef _GLIBCXX_USE_PTHREAD_MUTEX_CLOCKLOCK
#undef _GLIBCXX_USE_PTHREAD_RWLOCK_CLOCKLOCK
#undef _GLIBCXX_USE_PTHREAD_RWLOCK_T
#undef _GLIBCXX_HAVE_LINUX_FUTEX
