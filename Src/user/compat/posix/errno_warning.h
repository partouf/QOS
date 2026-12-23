// Included first in QOS's own programs (Src/user/CMakeLists.txt), not in
// POSIX programs (QOS_POSIX), libposix, the C library or the ports: every
// use of errno there is an error (-Werror=deprecated-declarations). errno
// (*__qos_errno(), picolibc's <errno.h>) is for POSIX and the code QOS
// takes from elsewhere; its own programs do without it.
//
// With -ftrack-macro-expansion=0 next to it: errno is a macro of a system
// header (picolibc's), and g++ takes the place of what such a macro
// expands to for one in that header, where it doesn't warn; so it takes
// the place the macro is used instead. Its uses in the system's headers
// (libstdc++'s std::stoi, ...) stay quiet.
//
// gcc only: clang reports a deprecated function used in a system header's
// template when the template is instantiated from outside one, as function
// templates are (at the end of the file), so libstdc++'s own errno would
// fail every program. The gcc build keeps the check.
#pragma once

#include <errno.h>

#if !defined(__clang__)

#ifdef __cplusplus
extern "C" {
#endif

int *__qos_errno(void) __attribute__((deprecated("errno: not in QOS's own programs; a POSIX program sets QOS_POSIX (Src/user/CMakeLists.txt)")));

#ifdef __cplusplus
}
#endif

#endif
