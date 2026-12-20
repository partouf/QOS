// Sockets for Linux programs (sockets.h)
#include "sockets.h"
#include "files.h"
#include "threads.h"
#include "translation.h"

#include "../compat/posix/readiness.h"
#include "../compat/posix/sockets/sockets.h"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <vector>

namespace linux_layer::sockets::detail {

// Linux's sockaddr_in, socklen_t and iovec are QOS's C library's
static_assert(sizeof(sockaddr_in) == 16 && offsetof(sockaddr_in, sin_port) == 2 && offsetof(sockaddr_in, sin_addr) == 4);
static_assert(sizeof(socklen_t) == 4);
static_assert(sizeof(iovec) == 2 * sizeof(void *));

// Linux's struct msghdr, with its size_t lengths
struct Message {
	void *name;
	std::uint32_t name_length;
	iovec *parts;
	std::uintptr_t part_count;
	void *control;
	std::uintptr_t control_length;
	std::int32_t flags;
};
static_assert(sizeof(Message) == (sizeof(void *) == 8 ? 56 : 28));

// Linux's struct mmsghdr
struct Messages {
	Message message;
	std::uint32_t length;
};
static_assert(sizeof(Messages) == (sizeof(void *) == 8 ? 64 : 32));

// Linux's timevals for SO_RCVTIMEO and SO_SNDTIMEO: a long each, i386's
// newer names (SO_RCVTIMEO_NEW, SO_SNDTIMEO_NEW) a 64-bit number each
struct LongTime {
	long seconds;
	long microseconds;
};
struct Time64 {
	std::int64_t seconds;
	std::int64_t microseconds;
};
constexpr int RECEIVE_TIMEOUT_NEW = 66;
constexpr int SEND_TIMEOUT_NEW = 67;

constexpr std::uint32_t LINUX_CLOSE_ON_EXEC = 02000000;	// SOCK_CLOEXEC
constexpr std::uint32_t WAIT_FOR_ONE = 0x10000;		// MSG_WAITFORONE
constexpr std::uint32_t CLOSE_ON_EXEC_FLAG = 1;		// FD_CLOEXEC for fcntl's F_SETFD (Linux's command 2)

std::intptr_t result_of(const std::intptr_t returned)
{
	return returned < 0 ? -translation::linux_error(errno) : returned;
}

std::int64_t now_ms()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000 + time.tv_nsec / 1000000;
}

// SO_RCVTIMEO's or SO_SNDTIMEO's time: milliseconds, 0 for good
std::int64_t timeout_of(const int descriptor, const int option)
{
	timeval time{};
	socklen_t length = sizeof(time);
	if (getsockopt(descriptor, SOL_SOCKET, option, &time, &length) != 0) {
		return 0;
	}
	return std::int64_t{time.tv_sec} * 1000 + (std::int64_t{time.tv_usec} + 999) / 1000;
}

// call() (a libposix call returning a size or -1) without waiting: the
// descriptor non-blocking for the time of it, under the lock. While it says
// EAGAIN on a descriptor the program didn't make non-blocking (nor the
// call: MSG_DONTWAIT), wait for events on it without the lock, at most the
// socket's timeout_option's time.
template <typename Call>
std::intptr_t waiting(const int descriptor, const short events, const int timeout_option, const bool is_nonblocking_call,
	const Call &call)
{
	namespace readiness = qos::posix::readiness;
	const int flags = fcntl(descriptor, F_GETFL);
	if (flags < 0) {
		return result_of(call());	// not open: the call says so
	}
	const bool may_wait = (flags & O_NONBLOCK) == 0 && !is_nonblocking_call;
	const auto timeout_ms = may_wait ? timeout_of(descriptor, timeout_option) : 0;
	const auto start = now_ms();
	for (;;) {
		if (may_wait) {
			fcntl(descriptor, F_SETFL, flags | O_NONBLOCK);
		}
		const std::intptr_t returned = call();
		const int error = errno;
		if (may_wait) {
			fcntl(descriptor, F_SETFL, flags);
		}
		errno = error;
		if (returned >= 0 || error != EAGAIN || !may_wait) {
			return result_of(returned);
		}
		const auto waited = now_ms() - start;
		if (timeout_ms > 0 && waited >= timeout_ms) {
			return result_of(returned);	// EAGAIN, as Linux says it
		}
		const pollfd asked{.fd = descriptor, .events = events, .revents = 0};
		auto targets = readiness::targets_of(&asked, 1);
		const threads::Unlocked unlocked;	// libposix isn't touched while it waits
		readiness::wait_once(targets, waited, timeout_ms > 0 ? timeout_ms - waited : -1);
	}
}

// After a new descriptor: SOCK_CLOEXEC as bin/linux keeps it (fcntl F_SETFD)
std::int32_t marked(const std::int32_t descriptor, const std::uint32_t flags)
{
	if (descriptor >= 0 && (flags & LINUX_CLOSE_ON_EXEC) != 0) {
		static_cast<void>(files::control(static_cast<std::uint32_t>(descriptor), 2, CLOSE_ON_EXEC_FLAG));
	}
	return descriptor;
}

// QOS's msghdr for Linux's, without control data (control_data does that)
msghdr own_message(const Message &message)
{
	msghdr own{};
	own.msg_name = message.name;
	own.msg_namelen = message.name_length;
	own.msg_iov = message.parts;
	own.msg_iovlen = static_cast<int>(message.part_count);
	return own;
}

// Linux's struct cmsghdr: its length a size_t, so in 64-bit its data starts
// 16 bytes in, where libposix's (a socklen_t) has 12 and aligns it to 16;
// SOL_SOCKET, SCM_RIGHTS and MSG_CTRUNC have Linux's values in both
struct ControlHeader {
	std::uintptr_t length;
	std::int32_t level;
	std::int32_t type;
};
constexpr std::uintptr_t control_align(const std::uintptr_t length)
{
	return (length + sizeof(std::uintptr_t) - 1) & ~(sizeof(std::uintptr_t) - 1);
}
constexpr std::uintptr_t CONTROL_HEADER = control_align(sizeof(ControlHeader));
constexpr std::uint32_t CLOSE_RECEIVED_ON_EXEC = 0x40000000;	// MSG_CMSG_CLOEXEC

// The descriptors a Linux message's control data passes (SCM_RIGHTS), in
// libposix's form into own (sized for them); false for anything else in it
bool control_data(const Message &message, std::vector<char> &own)
{
	std::vector<int> passed;
	const auto *const bytes = static_cast<const char *>(message.control);
	for (std::uintptr_t at = 0; message.control != nullptr && at + CONTROL_HEADER <= message.control_length;) {
		ControlHeader header;
		std::memcpy(&header, bytes + at, sizeof(header));
		if (header.length < CONTROL_HEADER || at + header.length > message.control_length
			|| header.level != SOL_SOCKET || header.type != SCM_RIGHTS) {
			return false;
		}
		const auto count = (header.length - CONTROL_HEADER) / sizeof(int);
		for (std::uintptr_t i = 0; i < count; ++i) {
			int descriptor;
			std::memcpy(&descriptor, bytes + at + CONTROL_HEADER + i * sizeof(int), sizeof(int));
			passed.push_back(descriptor);
		}
		at += control_align(header.length);
	}
	own.clear();
	if (!passed.empty()) {
		own.resize(CMSG_SPACE(passed.size() * sizeof(int)));
		auto *const header = reinterpret_cast<cmsghdr *>(own.data());
		header->cmsg_len = static_cast<socklen_t>(CMSG_LEN(passed.size() * sizeof(int)));
		header->cmsg_level = SOL_SOCKET;
		header->cmsg_type = SCM_RIGHTS;
		std::memcpy(CMSG_DATA(header), passed.data(), passed.size() * sizeof(int));
	}
	return true;
}

// The descriptors received (libposix's control data in own) into the Linux
// message's, as far as it has room (else MSG_CTRUNC, the rest closed);
// closed on exec if asked
void give_control_data(msghdr &own, Message &message, const bool closes_on_exec)
{
	std::uintptr_t used = 0;
	auto *const bytes = static_cast<char *>(message.control);
	for (auto *header = CMSG_FIRSTHDR(&own); header != nullptr; header = CMSG_NXTHDR(&own, header)) {
		if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
			continue;
		}
		const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
		const auto fits = message.control_length > used + CONTROL_HEADER
			? std::min<std::uintptr_t>(count, (message.control_length - used - CONTROL_HEADER) / sizeof(int)) : 0;
		for (std::uintptr_t i = 0; i < count; ++i) {
			int descriptor;
			std::memcpy(&descriptor, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
			if (i >= fits) {
				::close(descriptor);
				continue;
			}
			if (closes_on_exec) {
				static_cast<void>(files::control(static_cast<std::uint32_t>(descriptor), 2, CLOSE_ON_EXEC_FLAG));
			}
			std::memcpy(bytes + used + CONTROL_HEADER + i * sizeof(int), &descriptor, sizeof(int));
		}
		if (fits < count) {
			own.msg_flags |= MSG_CTRUNC;
		}
		if (fits != 0) {
			const ControlHeader linux_header{CONTROL_HEADER + fits * sizeof(int), SOL_SOCKET, SCM_RIGHTS};
			std::memcpy(bytes + used, &linux_header, sizeof(linux_header));
			used += control_align(linux_header.length);
		}
	}
	message.control_length = used;
}

// SO_RCVTIMEO and SO_SNDTIMEO in Linux's form (name: Linux's): QOS's
// option and timeval; false for every other option
bool time_option(const int name, const void *value, const std::uint32_t length, int &own_name, timeval &own)
{
	const bool is_new = name == RECEIVE_TIMEOUT_NEW || name == SEND_TIMEOUT_NEW;
	if (!is_new && name != SO_RCVTIMEO && name != SO_SNDTIMEO) {
		return false;
	}
	own_name = name == SO_RCVTIMEO || name == RECEIVE_TIMEOUT_NEW ? SO_RCVTIMEO : SO_SNDTIMEO;
	own = {};
	if (is_new && length >= sizeof(Time64)) {
		Time64 time;
		std::memcpy(&time, value, sizeof(time));
		own.tv_sec = static_cast<time_t>(time.seconds);
		own.tv_usec = static_cast<suseconds_t>(time.microseconds);
	} else if (!is_new && length >= sizeof(LongTime)) {
		LongTime time;
		std::memcpy(&time, value, sizeof(time));
		own.tv_sec = static_cast<time_t>(time.seconds);
		own.tv_usec = static_cast<suseconds_t>(time.microseconds);
	} else {
		own.tv_sec = -1;	// too short: EINVAL from libposix
	}
	return true;
}

} // namespace linux_layer::sockets::detail

namespace linux_layer::sockets {

std::int32_t open(const std::uint32_t domain, const std::uint32_t type, const std::uint32_t protocol)
{
	namespace detail = linux_layer::sockets::detail;
	const int descriptor = ::socket(static_cast<int>(domain), static_cast<int>(type & ~detail::LINUX_CLOSE_ON_EXEC),
		static_cast<int>(protocol));
	return descriptor < 0 ? -translation::linux_error(errno) : detail::marked(descriptor, type);
}

std::int32_t bind(const std::uint32_t descriptor, const void *const address, const std::uint32_t length)
{
	return translation::result_of(::bind(static_cast<int>(descriptor), static_cast<const sockaddr *>(address), length));
}

std::int32_t connect(const std::uint32_t descriptor, const void *const address, const std::uint32_t length)
{
	namespace posix_sockets = qos::posix::sockets;
	const int own = static_cast<int>(descriptor);
	if (length >= sizeof(sa_family_t) && static_cast<const sockaddr *>(address)->sa_family == AF_UNIX) {
		return translation::result_of(::connect(own, static_cast<const sockaddr *>(address), length));	// fs's: at once
	}
	const auto setup = posix_sockets::begin_connect(own, static_cast<const sockaddr *>(address), length);
	if (!setup) {
		return -translation::linux_error(setup.error());
	}
	if (!*setup) {
		return 0;	// a datagram socket: done
	}
	// the handshake without the lock (also on a non-blocking socket: then
	// it is done at once rather than "in progress")
	std::expected<netsockets::StreamInfo, netsockets::StreamError> info;
	{
		const threads::Unlocked unlocked;
		info = netsockets::connect(**setup);
	}
	const int error = posix_sockets::end_connect(own, info);
	return error == 0 ? 0 : -translation::linux_error(error);
}

std::int32_t listen(const std::uint32_t descriptor, const std::uint32_t backlog)
{
	return translation::result_of(::listen(static_cast<int>(descriptor), static_cast<int>(backlog)));
}

std::int32_t accept(const std::uint32_t descriptor, void *const address, std::uint32_t *const length, const std::uint32_t flags)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	const auto accepted = detail::waiting(own, POLLIN, SO_RCVTIMEO, false, [&] {
		return ::accept4(own, static_cast<sockaddr *>(address), length, static_cast<int>(flags & SOCK_NONBLOCK));
	});
	return detail::marked(static_cast<std::int32_t>(accepted), flags);
}

std::intptr_t send_to(const std::uint32_t descriptor, const void *const data, const std::uintptr_t size, const std::uint32_t flags,
	const void *const address, const std::uint32_t length)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLOUT, SO_SNDTIMEO, (flags & MSG_DONTWAIT) != 0, [&] {
		return ::sendto(own, data, size, static_cast<int>(flags), static_cast<const sockaddr *>(address), length);
	});
}

std::intptr_t receive_from(const std::uint32_t descriptor, void *const into, const std::uintptr_t size, const std::uint32_t flags,
	void *const address, std::uint32_t *const length)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLIN, SO_RCVTIMEO, (flags & MSG_DONTWAIT) != 0, [&] {
		return ::recvfrom(own, into, size, static_cast<int>(flags), static_cast<sockaddr *>(address), length);
	});
}

std::intptr_t send_message(const std::uint32_t descriptor, const void *const message, const std::uint32_t flags)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	const auto &linux_message = *static_cast<const detail::Message *>(message);
	auto own_message = detail::own_message(linux_message);
	std::vector<char> control;
	if (!detail::control_data(linux_message, control)) {
		return -translation::linux_error(EINVAL);
	}
	own_message.msg_control = control.empty() ? nullptr : control.data();
	own_message.msg_controllen = static_cast<socklen_t>(control.size());
	return detail::waiting(own, POLLOUT, SO_SNDTIMEO, (flags & MSG_DONTWAIT) != 0, [&] {
		return ::sendmsg(own, &own_message, static_cast<int>(flags));
	});
}

std::intptr_t receive_message(const std::uint32_t descriptor, void *const message, const std::uint32_t flags)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	auto &linux_message = *static_cast<detail::Message *>(message);
	auto own_message = detail::own_message(linux_message);
	// room for as many descriptors as Linux's control data has room for
	const auto room = linux_message.control != nullptr && linux_message.control_length > detail::CONTROL_HEADER
		? (linux_message.control_length - detail::CONTROL_HEADER) / sizeof(int) : 0;
	std::vector<char> control(room != 0 ? CMSG_SPACE(room * sizeof(int)) : 0);
	const auto own_flags = static_cast<int>(flags & ~detail::CLOSE_RECEIVED_ON_EXEC);
	const auto received = detail::waiting(own, POLLIN, SO_RCVTIMEO, (flags & MSG_DONTWAIT) != 0, [&] {
		own_message.msg_control = control.empty() ? nullptr : control.data();
		own_message.msg_controllen = static_cast<socklen_t>(control.size());
		return ::recvmsg(own, &own_message, own_flags);
	});
	if (received >= 0) {
		linux_message.name_length = own_message.msg_namelen;
		detail::give_control_data(own_message, linux_message, (flags & detail::CLOSE_RECEIVED_ON_EXEC) != 0);
		linux_message.flags = own_message.msg_flags;
	} else {
		linux_message.control_length = 0;
	}
	return received;
}

std::int32_t send_messages(const std::uint32_t descriptor, void *const messages, const std::uint32_t count, const std::uint32_t flags)
{
	namespace detail = linux_layer::sockets::detail;
	auto *const all = static_cast<detail::Messages *>(messages);
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto sent = send_message(descriptor, &all[i].message, flags);
		if (sent < 0) {
			return i > 0 ? static_cast<std::int32_t>(i) : static_cast<std::int32_t>(sent);
		}
		all[i].length = static_cast<std::uint32_t>(sent);
	}
	return static_cast<std::int32_t>(count);
}

std::int32_t receive_messages(const std::uint32_t descriptor, void *const messages, const std::uint32_t count,
	const std::uint32_t flags)
{
	namespace detail = linux_layer::sockets::detail;
	auto *const all = static_cast<detail::Messages *>(messages);
	for (std::uint32_t i = 0; i < count; ++i) {
		// after the first, only what is there (MSG_WAITFORONE), as Linux does when no timeout is given
		const auto own_flags = (flags & ~detail::WAIT_FOR_ONE) | (i > 0 && (flags & detail::WAIT_FOR_ONE) != 0 ? MSG_DONTWAIT : 0);
		const auto received = receive_message(descriptor, &all[i].message, own_flags);
		if (received < 0) {
			return i > 0 ? static_cast<std::int32_t>(i) : static_cast<std::int32_t>(received);
		}
		all[i].length = static_cast<std::uint32_t>(received);
	}
	return static_cast<std::int32_t>(count);
}

std::int32_t shut_down(const std::uint32_t descriptor, const std::uint32_t how)
{
	return translation::result_of(::shutdown(static_cast<int>(descriptor), static_cast<int>(how)));
}

std::int32_t own_name(const std::uint32_t descriptor, void *const address, std::uint32_t *const length)
{
	return translation::result_of(::getsockname(static_cast<int>(descriptor), static_cast<sockaddr *>(address), length));
}

std::int32_t peer_name(const std::uint32_t descriptor, void *const address, std::uint32_t *const length)
{
	return translation::result_of(::getpeername(static_cast<int>(descriptor), static_cast<sockaddr *>(address), length));
}

std::int32_t set_option(const std::uint32_t descriptor, const std::uint32_t level, const std::uint32_t name, const void *const value,
	const std::uint32_t length)
{
	namespace detail = linux_layer::sockets::detail;
	int own_name = 0;
	timeval time{};
	if (level == SOL_SOCKET && detail::time_option(static_cast<int>(name), value, length, own_name, time)) {
		return translation::result_of(setsockopt(static_cast<int>(descriptor), SOL_SOCKET, own_name, &time, sizeof(time)));
	}
	return translation::result_of(setsockopt(static_cast<int>(descriptor), static_cast<int>(level), static_cast<int>(name), value,
		length));
}

std::int32_t get_option(const std::uint32_t descriptor, const std::uint32_t level, const std::uint32_t name, void *const value,
	std::uint32_t *const length)
{
	namespace detail = linux_layer::sockets::detail;
	int own_name = 0;
	timeval time{};
	const detail::LongTime none{};
	if (level == SOL_SOCKET && detail::time_option(static_cast<int>(name), &none, sizeof(none), own_name, time)) {
		socklen_t own_length = sizeof(time);
		if (getsockopt(static_cast<int>(descriptor), SOL_SOCKET, own_name, &time, &own_length) != 0) {
			return -translation::linux_error(errno);
		}
		const bool is_new = name == detail::RECEIVE_TIMEOUT_NEW || name == detail::SEND_TIMEOUT_NEW;
		const detail::Time64 wide{time.tv_sec, time.tv_usec};
		const detail::LongTime narrow{static_cast<long>(time.tv_sec), static_cast<long>(time.tv_usec)};
		const auto size = is_new ? sizeof(wide) : sizeof(narrow);
		std::memcpy(value, is_new ? static_cast<const void *>(&wide) : static_cast<const void *>(&narrow),
			*length < size ? *length : size);
		*length = static_cast<std::uint32_t>(*length < size ? *length : size);
		return 0;
	}
	return translation::result_of(getsockopt(static_cast<int>(descriptor), static_cast<int>(level), static_cast<int>(name), value,
		length));
}

std::int32_t pair(const std::uint32_t domain, const std::uint32_t type, const std::uint32_t protocol, std::int32_t *const ends)
{
	return translation::result_of(::socketpair(static_cast<int>(domain), static_cast<int>(type), static_cast<int>(protocol), ends));
}

std::intptr_t socket_call(const std::uint32_t call, const std::uintptr_t *const arguments)
{
	// i386's SYS_SOCKET ... SYS_SENDMMSG (linux/net.h)
	enum : std::uint32_t {
		SOCKET = 1, BIND, CONNECT, LISTEN, ACCEPT, GETSOCKNAME, GETPEERNAME, SOCKETPAIR, SEND, RECV, SENDTO, RECVFROM,
		SHUTDOWN, SETSOCKOPT, GETSOCKOPT, SENDMSG, RECVMSG, ACCEPT4, RECVMMSG, SENDMMSG,
	};
	const auto *const a = arguments;
	const auto number = [a](const std::size_t i) { return static_cast<std::uint32_t>(a[i]); };
	const auto pointer = [a](const std::size_t i) { return reinterpret_cast<void *>(a[i]); };
	const auto length_pointer = [a](const std::size_t i) { return reinterpret_cast<std::uint32_t *>(a[i]); };
	switch (call) {
	case SOCKET: return open(number(0), number(1), number(2));
	case BIND: return bind(number(0), pointer(1), number(2));
	case CONNECT: return connect(number(0), pointer(1), number(2));
	case LISTEN: return listen(number(0), number(1));
	case ACCEPT: return accept(number(0), pointer(1), length_pointer(2), 0);
	case ACCEPT4: return accept(number(0), pointer(1), length_pointer(2), number(3));
	case GETSOCKNAME: return own_name(number(0), pointer(1), length_pointer(2));
	case GETPEERNAME: return peer_name(number(0), pointer(1), length_pointer(2));
	case SOCKETPAIR: return pair(number(0), number(1), number(2), static_cast<std::int32_t *>(pointer(3)));
	case SEND: return send_to(number(0), pointer(1), a[2], number(3), nullptr, 0);
	case RECV: return receive_from(number(0), pointer(1), a[2], number(3), nullptr, nullptr);
	case SENDTO: return send_to(number(0), pointer(1), a[2], number(3), pointer(4), number(5));
	case RECVFROM: return receive_from(number(0), pointer(1), a[2], number(3), pointer(4), length_pointer(5));
	case SHUTDOWN: return shut_down(number(0), number(1));
	case SETSOCKOPT: return set_option(number(0), number(1), number(2), pointer(3), number(4));
	case GETSOCKOPT: return get_option(number(0), number(1), number(2), pointer(3), length_pointer(4));
	case SENDMSG: return send_message(number(0), pointer(1), number(2));
	case RECVMSG: return receive_message(number(0), pointer(1), number(2));
	case SENDMMSG: return send_messages(number(0), pointer(1), number(2), number(3));
	case RECVMMSG: return receive_messages(number(0), pointer(1), number(2), number(3));
	default: return -translation::linux_error(EINVAL);
	}
}

bool is_socket(const std::uint32_t descriptor)
{
	int type = 0;
	socklen_t length = sizeof(type);
	return getsockopt(static_cast<int>(descriptor), SOL_SOCKET, SO_TYPE, &type, &length) == 0;
}

std::intptr_t read(const std::uint32_t descriptor, void *const into, const std::uintptr_t size)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLIN, SO_RCVTIMEO, false, [&] { return ::read(own, into, size); });
}

std::intptr_t write(const std::uint32_t descriptor, const void *const from, const std::uintptr_t size)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLOUT, SO_SNDTIMEO, false, [&] { return ::write(own, from, size); });
}

std::intptr_t read_parts(const std::uint32_t descriptor, const void *const parts, const std::uint32_t count)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLIN, SO_RCVTIMEO, false, [&] {
		return ::readv(own, static_cast<const iovec *>(parts), static_cast<int>(count));
	});
}

std::intptr_t write_parts(const std::uint32_t descriptor, const void *const parts, const std::uint32_t count)
{
	namespace detail = linux_layer::sockets::detail;
	const int own = static_cast<int>(descriptor);
	return detail::waiting(own, POLLOUT, SO_SNDTIMEO, false, [&] {
		return ::writev(own, static_cast<const iovec *>(parts), static_cast<int>(count));
	});
}

} // namespace linux_layer::sockets
