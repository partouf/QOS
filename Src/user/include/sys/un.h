// QOS: <sys/un.h> (picolibc has none): the address of a local socket.
// QOS has no local sockets (socket(AF_UNIX, ...) fails); the structure is
// for code that names it all the same.
#ifndef QOS_SYS_UN_H
#define QOS_SYS_UN_H

#include <sys/socket.h>

#define UNIX_PATH_MAX 108

struct sockaddr_un {
	sa_family_t sun_family;
	char sun_path[UNIX_PATH_MAX];
};

#endif
