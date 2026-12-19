// Sockets for Linux programs (Docs/LinuxPrograms.md, "Sockets"): Linux's
// socket calls on libposix's sockets (QOS's network stack: IPv4, TCP and
// UDP), whose constants and sockaddr_in are Linux's already. A call that
// waits (connect, accept, receiving, sending, read and write on a socket)
// is tried without waiting under the lock around the system calls, and
// waited for without it: on the socket (netsockets::wait, woken when it
// changes), so the program's other threads go on meanwhile.
#pragma once

#include <cstdint>

namespace linux_layer::sockets {

std::int32_t open(std::uint32_t domain, std::uint32_t type, std::uint32_t protocol);	// socket
std::int32_t bind(std::uint32_t descriptor, const void *address, std::uint32_t length);
std::int32_t connect(std::uint32_t descriptor, const void *address, std::uint32_t length);
std::int32_t listen(std::uint32_t descriptor, std::uint32_t backlog);
std::int32_t accept(std::uint32_t descriptor, void *address, std::uint32_t *length, std::uint32_t flags);	// accept4
std::intptr_t send_to(std::uint32_t descriptor, const void *data, std::uintptr_t size, std::uint32_t flags, const void *address,
	std::uint32_t length);
std::intptr_t receive_from(std::uint32_t descriptor, void *into, std::uintptr_t size, std::uint32_t flags, void *address,
	std::uint32_t *length);
std::intptr_t send_message(std::uint32_t descriptor, const void *message, std::uint32_t flags);	// sendmsg
std::intptr_t receive_message(std::uint32_t descriptor, void *message, std::uint32_t flags);	// recvmsg
std::int32_t send_messages(std::uint32_t descriptor, void *messages, std::uint32_t count, std::uint32_t flags);	// sendmmsg
std::int32_t receive_messages(std::uint32_t descriptor, void *messages, std::uint32_t count, std::uint32_t flags);	// recvmmsg (no timeout)
std::int32_t shut_down(std::uint32_t descriptor, std::uint32_t how);
std::int32_t own_name(std::uint32_t descriptor, void *address, std::uint32_t *length);	// getsockname
std::int32_t peer_name(std::uint32_t descriptor, void *address, std::uint32_t *length);	// getpeername
std::int32_t set_option(std::uint32_t descriptor, std::uint32_t level, std::uint32_t name, const void *value, std::uint32_t length);
std::int32_t get_option(std::uint32_t descriptor, std::uint32_t level, std::uint32_t name, void *value, std::uint32_t *length);
std::int32_t pair(std::uint32_t domain, std::uint32_t type, std::uint32_t protocol, std::int32_t *ends);	// socketpair

// i386's socketcall: call (SYS_SOCKET, ...) with its arguments in an array
std::intptr_t socket_call(std::uint32_t call, const std::uintptr_t *arguments);

// Whether descriptor is a socket; read and write on one wait as recv and send
bool is_socket(std::uint32_t descriptor);
std::intptr_t read(std::uint32_t descriptor, void *into, std::uintptr_t size);
std::intptr_t write(std::uint32_t descriptor, const void *from, std::uintptr_t size);
std::intptr_t read_parts(std::uint32_t descriptor, const void *parts, std::uint32_t count);	// readv
std::intptr_t write_parts(std::uint32_t descriptor, const void *parts, std::uint32_t count);	// writev

} // namespace linux_layer::sockets
