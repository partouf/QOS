// QOS: <sys/un.h> (picolibc has none): the address of a local socket
// (AF_UNIX streams, on fs's local sockets: a path is a name there, no file
// is made; an abstract name starts with '\0').
#ifndef QOS_SYS_UN_H
#define QOS_SYS_UN_H

#include <sys/socket.h>

#define UNIX_PATH_MAX 108

struct sockaddr_un {
	sa_family_t sun_family;
	char sun_path[UNIX_PATH_MAX];
};

#endif
