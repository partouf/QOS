// -*- C++ -*-
// libstdc++'s configuration as gcc made it for glibc, adjusted for the C
// library of QOS programs (picolibc, third_party/picolibc): no threads, no
// thread-local storage, no glibc stdio internals, no tm_zone, no extern
// templates. Found ahead
// of gcc's own (Src/user/runtime/include comes first), which it includes.
#include_next <bits/c++config.h>

#undef _GLIBCXX_HAS_GTHREADS
#undef _GLIBCXX_HAVE_TLS
#undef _GLIBCXX_USE_GLIBC_STDIO_EXT
#undef _GLIBCXX_USE_STDIO_LOCKING
#undef _GLIBCXX_USE_STRUCT_TM_TM_ZONE

// No libstdc++ is linked (programs and modules have their own runtime):
// what it would hold of the templates it instantiates itself
// (std::string's members, ...) is instantiated where it is used instead
#undef _GLIBCXX_EXTERN_TEMPLATE
#define _GLIBCXX_EXTERN_TEMPLATE 0
