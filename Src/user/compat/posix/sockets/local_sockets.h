#pragma once
// Local sockets (AF_UNIX, <sys/un.h>): a kind of the descriptor table
// (descriptors.h) on fs's local sockets (qos/modules/fs.h). sockets.cpp's
// calls hand a local socket's descriptor here. SOCK_STREAM and SOCK_SEQPACKET;
// a path is a name in fs, no file is made (abstract names, a leading
// '\0', as well); SCM_RIGHTS passes memfds (shared_memory.h) and local
// sockets.
#include "descriptors.h"

#include <sys/socket.h>
#include <sys/types.h>

#include <cstddef>
#include <span>

namespace qos::posix::local_sockets {

extern const descriptors::Operations OPERATIONS;

// Whether fd is one of these
bool is_local(int fd);

// As the <sys/socket.h> calls, for these; errno and -1 if they fail
int socket(int type, int protocol);
int socketpair(int type, int protocol, int fds[2]);
int bind(int fd, const struct sockaddr *address, socklen_t length);
int connect(int fd, const struct sockaddr *address, socklen_t length);
int listen(int fd);
int accept(int fd, struct sockaddr *address, socklen_t *length, int flags);
ssize_t send(int fd, std::span<const std::byte> data, int flags);
ssize_t receive(int fd, std::span<std::byte> into, int flags);
ssize_t sendmsg(int fd, const struct msghdr *message, int flags);
ssize_t recvmsg(int fd, struct msghdr *message, int flags);
int shutdown(int fd, int how);
int getsockname(int fd, struct sockaddr *address, socklen_t *length);
int getpeername(int fd, struct sockaddr *address, socklen_t *length);
int setsockopt(int fd, int level, int name, const void *value, socklen_t length);
int getsockopt(int fd, int level, int name, void *value, socklen_t *length);

} // namespace qos::posix::local_sockets
