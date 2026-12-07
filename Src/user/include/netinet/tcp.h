// QOS: <netinet/tcp.h> (Docs/PosixSockets.md): TCP's socket options, with
// Linux's values. TCP_NODELAY is accepted (QOS sends at once anyway); the
// others getsockopt/setsockopt refuse with ENOPROTOOPT.
#ifndef QOS_NETINET_TCP_H
#define QOS_NETINET_TCP_H

#define TCP_NODELAY 1
#define TCP_MAXSEG 2
#define TCP_CORK 3
#define TCP_KEEPIDLE 4
#define TCP_KEEPINTVL 5
#define TCP_KEEPCNT 6

#endif
