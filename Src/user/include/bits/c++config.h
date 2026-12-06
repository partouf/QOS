// -*- C++ -*-
// libstdc++'s configuration as gcc made it for glibc, adjusted for the C
// library of QOS programs (picolibc, third_party/picolibc): no threads, no
// thread-local storage, no glibc stdio internals, no tm_zone. Found ahead
// of gcc's own (Src/user/include comes first), which it includes.
#include_next <bits/c++config.h>

#undef _GLIBCXX_HAS_GTHREADS
#undef _GLIBCXX_HAVE_TLS
#undef _GLIBCXX_USE_GLIBC_STDIO_EXT
#undef _GLIBCXX_USE_STDIO_LOCKING
#undef _GLIBCXX_USE_STRUCT_TM_TM_ZONE
