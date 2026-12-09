// QOS: <net/if.h> (picolibc has none): network interfaces by name. QOS
// names none to programs yet: if_nametoindex finds nothing (0, ENXIO)
// (libposix, Src/user/compat/posix/names.cpp)
#ifndef QOS_NET_IF_H
#define QOS_NET_IF_H

#include <sys/cdefs.h>

_BEGIN_STD_C

#define IF_NAMESIZE 16

unsigned int if_nametoindex(const char *name);
char *if_indextoname(unsigned int index, char *name);

_END_STD_C

#endif
