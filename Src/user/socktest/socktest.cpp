// socktest: tests the POSIX sockets of programs (libposix on the module
// netsockets, Src/user/compat/posix/sockets/sockets.cpp, readiness.cpp; plain POSIX
// calls, as portable code makes them). Prints every check that fails and a
// summary; exits with the number of failures. "socktest local" runs only
// the checks that need nobody else; the rest need the host side
// (tools/tests/socktest_host.py) on QEMU's user network:
//   10.0.2.2:7101  a UDP echo server
//   10.0.2.2:7102  a TCP echo server; nothing on 7199
//   7000 (TCP) and 7001 (UDP) forwarded to this program: a client
//                  connects, sends a line and expects it back; a sender
//                  sends "udp in" and expects "udp back"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "qos/runtime/program.h"

#include <cstdint>
#include <string_view>

namespace socktest::detail {

constexpr const char *HOST = "10.0.2.2";
constexpr std::uint16_t UDP_ECHO = 7101;
constexpr std::uint16_t TCP_ECHO = 7102;
constexpr std::uint16_t NOBODY = 7199;
constexpr std::uint16_t TCP_IN = 7000;
constexpr std::uint16_t UDP_IN = 7001;
constexpr std::size_t BIG = 65536;

int checks;
int failures;
unsigned char data[BIG];
unsigned char back[BIG];

void check(const char *what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		printf("socktest FAIL: %s (errno %d: %s)\n", what, errno, strerror(errno));
	}
}

sockaddr_in address_of(const char *host, const std::uint16_t port)
{
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	inet_pton(AF_INET, host, &address.sin_addr);
	return address;
}

sockaddr *as_sockaddr(sockaddr_in &address)
{
	return reinterpret_cast<sockaddr *>(&address);
}

void set_timeout(const int fd, const int option, const long ms)
{
	timeval time{.tv_sec = ms / 1000, .tv_usec = static_cast<suseconds_t>(ms % 1000 * 1000)};
	setsockopt(fd, SOL_SOCKET, option, &time, sizeof(time));
}

long now_ms()
{
	timespec time{};
	clock_gettime(CLOCK_MONOTONIC, &time);
	return time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

std::uint16_t local_port(const int fd)
{
	sockaddr_in address{};
	socklen_t length = sizeof(address);
	return getsockname(fd, as_sockaddr(address), &length) == 0 ? ntohs(address.sin_port) : 0;
}

bool is_error(const int result, const int error)
{
	return result == -1 && errno == error;
}

void test_local()
{
	check("socket(AF_INET6): EAFNOSUPPORT", is_error(socket(AF_INET6, SOCK_DGRAM, 0), EAFNOSUPPORT));
	check("socket(type 99): EINVAL", is_error(socket(AF_INET, 99, 0), EINVAL));
	char byte;
	const int file = open("etc/hosts", O_RDONLY);
	check("recv on a file: ENOTSOCK", is_error(static_cast<int>(recv(file, &byte, 1, 0)), ENOTSOCK));
	close(file);
	check("recv on a closed descriptor: EBADF", is_error(static_cast<int>(recv(file, &byte, 1, 0)), EBADF));

	const int udp = socket(AF_INET, SOCK_DGRAM, 0);
	check("socket(SOCK_DGRAM)", udp >= 3);
	check("send unconnected: EDESTADDRREQ", is_error(static_cast<int>(send(udp, "x", 1, 0)), EDESTADDRREQ));
	sockaddr_in any = address_of("0.0.0.0", 0);
	check("bind to port 0", bind(udp, as_sockaddr(any), sizeof(any)) == 0);
	check("getsockname: a free port", local_port(udp) >= 49152);
	check("bind twice: EINVAL", is_error(bind(udp, as_sockaddr(any), sizeof(any)), EINVAL));
	check("recv MSG_DONTWAIT: EAGAIN", is_error(static_cast<int>(recv(udp, &byte, 1, MSG_DONTWAIT)), EAGAIN));
	const int flags = fcntl(udp, F_GETFL);
	check("fcntl F_SETFL O_NONBLOCK", fcntl(udp, F_SETFL, flags | O_NONBLOCK) == 0 && (fcntl(udp, F_GETFL) & O_NONBLOCK) != 0);
	check("recv with O_NONBLOCK: EAGAIN", is_error(static_cast<int>(recv(udp, &byte, 1, 0)), EAGAIN));
	fcntl(udp, F_SETFL, flags);
	set_timeout(udp, SO_RCVTIMEO, 300);
	const long start = now_ms();
	const bool timed_out = is_error(static_cast<int>(recv(udp, &byte, 1, 0)), EAGAIN);
	const long waited = now_ms() - start;
	check("SO_RCVTIMEO 300 ms: EAGAIN after it", timed_out && waited >= 250 && waited < 2000);
	int type = 0;
	socklen_t length = sizeof(type);
	check("getsockopt SO_TYPE", getsockopt(udp, SOL_SOCKET, SO_TYPE, &type, &length) == 0 && type == SOCK_DGRAM);
	sockaddr_in peer{};
	length = sizeof(peer);
	check("getpeername unconnected: ENOTCONN", is_error(getpeername(udp, as_sockaddr(peer), &length), ENOTCONN));

	sockaddr_in fixed = address_of("0.0.0.0", 7200);
	const int first = socket(AF_INET, SOCK_DGRAM, 0);
	const int second = socket(AF_INET, SOCK_DGRAM, 0);
	check("bind port 7200", bind(first, as_sockaddr(fixed), sizeof(fixed)) == 0 && local_port(first) == 7200);
	check("bind port 7200 again: EADDRINUSE", is_error(bind(second, as_sockaddr(fixed), sizeof(fixed)), EADDRINUSE));
	close(first);
	close(second);
	close(udp);

	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	check("listen without bind", listen(listener, 4) == 0 && local_port(listener) >= 49152);
	int is_listening = 0;
	length = sizeof(is_listening);
	check("getsockopt SO_ACCEPTCONN", getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, &is_listening, &length) == 0 && is_listening == 1);
	pollfd one{.fd = listener, .events = POLLIN, .revents = 0};
	check("poll on an idle listener: nothing", poll(&one, 1, 0) == 0);
	check("connect a listener: EINVAL", is_error(connect(listener, as_sockaddr(any), sizeof(any)), EINVAL));
	close(listener);
	int value = 1;
	const int stream = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	check("setsockopt SO_REUSEADDR, TCP_NODELAY", setsockopt(stream, SOL_SOCKET, SO_REUSEADDR, &value, sizeof(value)) == 0
		&& setsockopt(stream, IPPROTO_TCP, TCP_NODELAY, &value, sizeof(value)) == 0);
	check("send unconnected stream: ENOTCONN", is_error(static_cast<int>(send(stream, "x", 1, 0)), ENOTCONN));
	check("setsockopt unknown: ENOPROTOOPT", is_error(setsockopt(stream, SOL_SOCKET, 12345, &value, sizeof(value)), ENOPROTOOPT));
	close(stream);
}

void test_udp()
{
	const int udp = socket(AF_INET, SOCK_DGRAM, 0);
	set_timeout(udp, SO_RCVTIMEO, 3000);
	sockaddr_in echo = address_of(HOST, UDP_ECHO);
	check("udp sendto", sendto(udp, "ping udp", 8, 0, as_sockaddr(echo), sizeof(echo)) == 8);
	char text[64] = {};
	sockaddr_in from{};
	socklen_t length = sizeof(from);
	const auto got = recvfrom(udp, text, sizeof(text), 0, as_sockaddr(from), &length);
	check("udp recvfrom: the echo", got == 8 && memcmp(text, "ping udp", 8) == 0);
	check("udp recvfrom: from the echo server", ntohs(from.sin_port) == UDP_ECHO && from.sin_addr.s_addr == echo.sin_addr.s_addr);
	check("udp: a port after sendto", local_port(udp) >= 49152);
	close(udp);

	const int connected = socket(AF_INET, SOCK_DGRAM, 0);
	set_timeout(connected, SO_RCVTIMEO, 3000);
	check("udp connect", connect(connected, as_sockaddr(echo), sizeof(echo)) == 0);
	sockaddr_in peer{};
	length = sizeof(peer);
	check("udp getpeername", getpeername(connected, as_sockaddr(peer), &length) == 0 && ntohs(peer.sin_port) == UDP_ECHO);
	check("udp send connected", send(connected, "hello again", 11, 0) == 11);
	pollfd one{.fd = connected, .events = POLLIN, .revents = 0};
	check("udp poll: readable", poll(&one, 1, 3000) == 1 && (one.revents & POLLIN) != 0);
	memset(text, 0, sizeof(text));
	check("udp recv MSG_PEEK", recv(connected, text, sizeof(text), MSG_PEEK) == 11 && memcmp(text, "hello again", 11) == 0);
	memset(text, 0, sizeof(text));
	check("udp recv after the peek: the same", recv(connected, text, 5, 0) == 5 && memcmp(text, "hello", 5) == 0);
	check("udp: the rest of a datagram is gone", is_error(static_cast<int>(recv(connected, text, sizeof(text), MSG_DONTWAIT)), EAGAIN));
	check("udp sendto on a connected socket: EISCONN", is_error(static_cast<int>(sendto(connected, "x", 1, 0, as_sockaddr(echo), sizeof(echo))), EISCONN));
	close(connected);

	const int inbound = socket(AF_INET, SOCK_DGRAM, 0);
	sockaddr_in here = address_of("0.0.0.0", UDP_IN);
	check("udp bind 7001", bind(inbound, as_sockaddr(here), sizeof(here)) == 0);
	set_timeout(inbound, SO_RCVTIMEO, 30000);
	memset(text, 0, sizeof(text));
	length = sizeof(from);
	const auto in = recvfrom(inbound, text, sizeof(text), 0, as_sockaddr(from), &length);
	check("udp in: from the host", in == 6 && memcmp(text, "udp in", 6) == 0);
	check("udp in: answered", in > 0 && sendto(inbound, "udp back", 8, 0, as_sockaddr(from), length) == 8);
	close(inbound);
}

void test_tcp()
{
	const int refused = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in nobody = address_of(HOST, NOBODY);
	check("tcp connect to nobody: ECONNREFUSED", is_error(connect(refused, as_sockaddr(nobody), sizeof(nobody)), ECONNREFUSED));
	close(refused);

	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	addrinfo *found = nullptr;
	check("getaddrinfo host 7102", getaddrinfo("host", "7102", &hints, &found) == 0 && found != nullptr);
	if (found == nullptr) {
		return;
	}
	const int fd = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
	check("tcp connect to the echo server", connect(fd, found->ai_addr, found->ai_addrlen) == 0);
	freeaddrinfo(found);
	sockaddr_in name{};
	socklen_t length = sizeof(name);
	check("tcp getpeername", getpeername(fd, as_sockaddr(name), &length) == 0 && ntohs(name.sin_port) == TCP_ECHO);
	length = sizeof(name);
	char text[INET_ADDRSTRLEN] = {};
	check("tcp getsockname: this host", getsockname(fd, as_sockaddr(name), &length) == 0
		&& inet_ntop(AF_INET, &name.sin_addr, text, sizeof(text)) != nullptr && strcmp(text, "10.0.2.15") == 0);

	for (std::size_t i = 0; i < BIG; ++i) {
		data[i] = static_cast<unsigned char>(i * 7 + i / 251);
	}
	check("tcp send 64KB", send(fd, data, BIG, MSG_NOSIGNAL) == static_cast<ssize_t>(BIG));
	set_timeout(fd, SO_RCVTIMEO, 10000);
	check("tcp recv MSG_WAITALL 64KB", recv(fd, back, BIG, MSG_WAITALL) == static_cast<ssize_t>(BIG));
	check("tcp: the echo is the same", memcmp(data, back, BIG) == 0);
	set_timeout(fd, SO_RCVTIMEO, 0);

	const int flags = fcntl(fd, F_GETFL);
	fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	check("tcp recv non-blocking: EAGAIN", is_error(static_cast<int>(recv(fd, back, 16, 0)), EAGAIN));
	fcntl(fd, F_SETFL, flags);
	fd_set writable;
	FD_ZERO(&writable);
	FD_SET(fd, &writable);
	timeval zero{};
	check("tcp select writable", select(fd + 1, nullptr, &writable, nullptr, &zero) == 1 && FD_ISSET(fd, &writable));

	check("tcp write, then select readable", write(fd, "poll me\n", 8) == 8);
	fd_set readable;
	FD_ZERO(&readable);
	FD_SET(fd, &readable);
	timeval three{.tv_sec = 3, .tv_usec = 0};
	check("tcp select readable within 3 s", select(fd + 1, &readable, nullptr, nullptr, &three) == 1 && FD_ISSET(fd, &readable));
	char line[32] = {};
	check("tcp read the echo", read(fd, line, 8) == 8 && memcmp(line, "poll me\n", 8) == 0);

	const int copy = fd;
	FILE *stream = fdopen(copy, "r+");
	check("tcp fdopen", stream != nullptr);
	if (stream != nullptr) {
		fputs("line one\n", stream);
		fflush(stream);
		memset(line, 0, sizeof(line));
		check("tcp fgets the echo", fgets(line, sizeof(line), stream) != nullptr && strcmp(line, "line one\n") == 0);
	}
	int error = -1;
	length = sizeof(error);
	check("tcp SO_ERROR 0", getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0);
	check("tcp shutdown SHUT_RDWR", shutdown(fd, SHUT_RDWR) == 0);
	check("tcp recv after shutdown: 0", recv(fd, line, sizeof(line), 0) == 0);
	check("tcp send after shutdown: EPIPE", is_error(static_cast<int>(send(fd, "x", 1, MSG_NOSIGNAL)), EPIPE));
	if (stream != nullptr) {
		fclose(stream);	// closes fd
	} else {
		close(fd);
	}

	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in here = address_of("0.0.0.0", TCP_IN);
	check("tcp bind 7000", bind(listener, as_sockaddr(here), sizeof(here)) == 0);
	check("tcp listen 7000", listen(listener, SOMAXCONN) == 0 && local_port(listener) == TCP_IN);
	fd_set ready;
	FD_ZERO(&ready);
	FD_SET(listener, &ready);
	timeval wait{.tv_sec = 30, .tv_usec = 0};
	check("tcp select on the listener: a connection", select(listener + 1, &ready, nullptr, nullptr, &wait) == 1);
	sockaddr_in client{};
	length = sizeof(client);
	const int accepted = accept4(listener, as_sockaddr(client), &length, 0);
	check("tcp accept", accepted >= 0 && client.sin_family == AF_INET);
	std::size_t echoed = 0;
	char buffer[256];
	for (;;) {
		const auto count = recv(accepted, buffer, sizeof(buffer), 0);
		if (count <= 0) {
			check("tcp accepted: the client ended", count == 0);
			break;
		}
		check("tcp accepted: echo", send(accepted, buffer, static_cast<std::size_t>(count), 0) == count);
		echoed += static_cast<std::size_t>(count);
	}
	check("tcp accepted: something echoed", echoed > 0);
	close(accepted);
	close(listener);
}

// getifaddrs and the interfaces' names: an IPv4 address on a running
// interface, its broadcast address from its netmask, the name both ways
void test_interfaces()
{
	ifaddrs *list = nullptr;
	check("getifaddrs", getifaddrs(&list) == 0 && list != nullptr);
	const ifaddrs *with_address = nullptr;
	for (auto *entry = list; entry != nullptr; entry = entry->ifa_next) {
		if (entry->ifa_addr != nullptr && entry->ifa_addr->sa_family == AF_INET && with_address == nullptr) {
			with_address = entry;
		}
	}
	check("getifaddrs: an IPv4 address, up and running", with_address != nullptr
		&& (with_address->ifa_flags & (IFF_UP | IFF_RUNNING | IFF_BROADCAST)) == (IFF_UP | IFF_RUNNING | IFF_BROADCAST));
	if (with_address != nullptr) {
		const auto address = reinterpret_cast<const sockaddr_in *>(with_address->ifa_addr)->sin_addr.s_addr;
		const auto mask = reinterpret_cast<const sockaddr_in *>(with_address->ifa_netmask)->sin_addr.s_addr;
		const auto broadcast = reinterpret_cast<const sockaddr_in *>(with_address->ifa_broadaddr)->sin_addr.s_addr;
		check("getifaddrs: the broadcast address from the netmask", mask != 0 && broadcast == (address | ~mask));
		const auto index = if_nametoindex(with_address->ifa_name);
		char name[IF_NAMESIZE] = {};
		check("if_nametoindex and back", index != 0 && if_indextoname(index, name) == name
			&& strcmp(name, with_address->ifa_name) == 0);
	}
	freeifaddrs(list);
	errno = 0;
	check("if_nametoindex: no such interface, ENXIO", if_nametoindex("nothing0") == 0 && errno == ENXIO);
	check("if_indextoname: no such index, ENXIO", if_indextoname(999, nullptr) == nullptr && errno == ENXIO);
}

} // namespace socktest::detail

int main()
{
	namespace detail = socktest::detail;
	const auto arguments = qos::runtime::arguments();
	const bool is_local_only = !arguments.empty() && arguments[0] == std::string_view{"local"};
	detail::test_local();
	detail::test_interfaces();
	if (!is_local_only) {
		detail::test_udp();
		detail::test_tcp();
	}
	printf("socktest: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
