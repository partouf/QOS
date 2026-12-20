// QOS: <ifaddrs.h> (picolibc has none): the network interfaces and their
// addresses, as glibc and the BSDs have it. One entry for each IPv4 address
// of each interface (netdev's devices, with netstack's settings), one with
// ifa_addr NULL for an interface without an address. No loopback, no
// AF_PACKET entries. (libposix, Src/user/compat/posix/sockets/interfaces.cpp)
#ifndef QOS_IFADDRS_H
#define QOS_IFADDRS_H

#include <sys/cdefs.h>
#include <sys/socket.h>

_BEGIN_STD_C

struct ifaddrs {
	struct ifaddrs *ifa_next;
	char *ifa_name;			/* "e1000_0" (<net/if.h>) */
	unsigned int ifa_flags;		/* IFF_UP, IFF_BROADCAST, IFF_RUNNING */
	struct sockaddr *ifa_addr;	/* a sockaddr_in, or NULL */
	struct sockaddr *ifa_netmask;
	union {
		struct sockaddr *ifu_broadaddr;	/* with IFF_BROADCAST */
		struct sockaddr *ifu_dstaddr;
	} ifa_ifu;
	void *ifa_data;			/* NULL */
};

#ifndef ifa_broadaddr
#define ifa_broadaddr ifa_ifu.ifu_broadaddr
#endif
#ifndef ifa_dstaddr
#define ifa_dstaddr ifa_ifu.ifu_dstaddr
#endif

/* The list into *list (free it with freeifaddrs); -1 with errno ENOMEM if
   there is no memory for it. No network device: an empty list (NULL), 0. */
int getifaddrs(struct ifaddrs **list);
void freeifaddrs(struct ifaddrs *list);

_END_STD_C

#endif
