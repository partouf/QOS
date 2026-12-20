// QOS: picolibc's <arpa/inet.h> (the byte-order macros htons, ntohl, ...)
// and the address conversions it doesn't have (libposix,
// Src/user/compat/posix/sockets/addresses.cpp). Found ahead of picolibc's, which it
// includes.
#include_next <arpa/inet.h>

#ifndef QOS_ARPA_INET_H
#define QOS_ARPA_INET_H

#include <netinet/in.h>

_BEGIN_STD_C

// "a.b.c.d" (af AF_INET) or IPv6's text (AF_INET6) into dst (a struct
// in_addr or in6_addr): 1, 0 if src isn't one, -1 (EAFNOSUPPORT) for
// another family
int inet_pton(int af, const char *__restrict src, void *__restrict dst);

// The address at src as text into dst (size bytes): dst, or NULL (ENOSPC,
// EAFNOSUPPORT)
const char *inet_ntop(int af, const void *__restrict src, char *__restrict dst, socklen_t size);

// The older forms, IPv4 only: inet_aton is inet_pton (1 or 0); inet_addr
// gives INADDR_NONE for a bad address; inet_ntoa's text is in a static
// buffer
int inet_aton(const char *src, struct in_addr *dst);
in_addr_t inet_addr(const char *src);
char *inet_ntoa(struct in_addr address);

_END_STD_C

#endif
