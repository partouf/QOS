// QOS: <net/if.h> (picolibc has none): network interfaces by name, and the
// flags getifaddrs gives them (Linux's values). An interface is a network
// device of the module netdev, named after its driver and number
// ("e1000_0"); its index is its place in netdev's list, from 1
// (libposix, Src/user/compat/posix/sockets/interfaces.cpp)
#ifndef QOS_NET_IF_H
#define QOS_NET_IF_H

#include <sys/cdefs.h>

_BEGIN_STD_C

#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE

#define IFF_UP 0x1		/* it has settings (etc/network.conf) */
#define IFF_BROADCAST 0x2	/* broadcast addresses work */
#define IFF_LOOPBACK 0x8	/* never set: QOS has no loopback device */
#define IFF_RUNNING 0x40	/* its link is up */
#define IFF_MULTICAST 0x1000	/* never set: no multicast */

unsigned int if_nametoindex(const char *name);
char *if_indextoname(unsigned int index, char *name);

_END_STD_C

#endif
