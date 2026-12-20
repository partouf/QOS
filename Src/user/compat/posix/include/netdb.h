// QOS: <netdb.h> (Docs/PosixSockets.md): names to addresses and back, with
// Linux's values and layouts: numeric addresses, etc/hosts and DNS
// (libposix, Src/user/compat/posix/sockets/names.cpp). IPv4 only.
#ifndef QOS_NETDB_H
#define QOS_NETDB_H

#include <sys/socket.h>
#include <netinet/in.h>

_BEGIN_STD_C

struct addrinfo {
	int ai_flags;
	int ai_family;
	int ai_socktype;
	int ai_protocol;
	socklen_t ai_addrlen;
	struct sockaddr *ai_addr;
	char *ai_canonname;
	struct addrinfo *ai_next;
};

struct hostent {
	char *h_name;
	char **h_aliases;
	int h_addrtype;
	int h_length;
	char **h_addr_list;
};
#define h_addr h_addr_list[0]

// addrinfo flags
#define AI_PASSIVE 0x0001
#define AI_CANONNAME 0x0002
#define AI_NUMERICHOST 0x0004
#define AI_V4MAPPED 0x0008
#define AI_ALL 0x0010
#define AI_ADDRCONFIG 0x0020
#define AI_NUMERICSERV 0x0400

// getaddrinfo's and getnameinfo's errors
#define EAI_BADFLAGS (-1)
#define EAI_NONAME (-2)
#define EAI_AGAIN (-3)
#define EAI_FAIL (-4)
#define EAI_NODATA (-5)	// the name has no address (glibc's, with _GNU_SOURCE)
#define EAI_FAMILY (-6)
#define EAI_SOCKTYPE (-7)
#define EAI_SERVICE (-8)
#define EAI_MEMORY (-10)
#define EAI_SYSTEM (-11)
#define EAI_OVERFLOW (-12)

// getnameinfo flags and sizes
#define NI_NUMERICHOST 1
#define NI_NUMERICSERV 2
#define NI_NOFQDN 4
#define NI_NAMEREQD 8
#define NI_DGRAM 16
#define NI_MAXHOST 1025
#define NI_MAXSERV 32

// gethostbyname's errors (h_errno)
#define HOST_NOT_FOUND 1
#define TRY_AGAIN 2
#define NO_RECOVERY 3
#define NO_DATA 4
#define NO_ADDRESS NO_DATA
extern int h_errno;

int getaddrinfo(const char *__restrict node, const char *__restrict service, const struct addrinfo *__restrict hints,
	struct addrinfo **__restrict result);
void freeaddrinfo(struct addrinfo *list);
const char *gai_strerror(int error);
int getnameinfo(const struct sockaddr *__restrict address, socklen_t address_length, char *__restrict host,
	socklen_t host_length, char *__restrict service, socklen_t service_length, int flags);

// The old interface: one static result, overwritten by the next call
struct hostent *gethostbyname(const char *name);

// Protocols by name or number: QOS's few (ip, icmp, tcp, udp, ipv6, raw;
// no etc/protocols); one static result, as gethostbyname's
struct protoent {
	char *p_name;
	char **p_aliases;
	int p_proto;
};

struct protoent *getprotobyname(const char *name);
struct protoent *getprotobynumber(int protocol);

// Services by name or port: the well-known ones getaddrinfo knows (no
// etc/services), for "tcp" and "udp" (or protocol NULL: "tcp"); s_port in
// network order; one static result, as gethostbyname's
struct servent {
	char *s_name;
	char **s_aliases;
	int s_port;
	char *s_proto;
};

struct servent *getservbyname(const char *name, const char *protocol);
struct servent *getservbyport(int port, const char *protocol);

_END_STD_C

#endif
