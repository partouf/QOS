// LLVM on QOS (ports/llvm, see c++config.h here): libstdc++'s threads on
// POSIX threads (libposix's), instead of the single-threaded ones of QOS's
// programs. Called directly, not through weak references: a static
// program has no other way to tell whether it has threads, and without
// them std::call_once would fail.
#define _GLIBCXX_GTHREAD_USE_WEAK 0
#include <bits/gthr-posix.h>
