// Host test of libposix's pure socket parts (Src/user/compat/posix:
// socket_addresses, socket_errors; tools/tests/run.sh)
#include "sockets/socket_addresses.h"
#include "sockets/socket_errors.h"

#include <arpa/inet.h>
#include <errno.h>

#include <cstdio>
#include <cstring>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

void test_addresses()
{
	namespace socket_addresses = qos::posix::socket_addresses;
	sockaddr_in in{};
	in.sin_family = AF_INET;
	in.sin_port = htons(7102);
	inet_pton(AF_INET, "10.0.2.2", &in.sin_addr);
	const auto endpoint = socket_addresses::endpoint_of(reinterpret_cast<sockaddr *>(&in), sizeof(in));
	check(endpoint && endpoint->port == 7102 && endpoint->address.octets[0] == 10 && endpoint->address.octets[3] == 2,
		"endpoint_of: address and port");
	check(socket_addresses::endpoint_of(nullptr, sizeof(in)).error() == EFAULT, "endpoint_of: null");
	check(socket_addresses::endpoint_of(reinterpret_cast<sockaddr *>(&in), sizeof(in) - 1).error() == EINVAL,
		"endpoint_of: short");
	sockaddr_in6 six{};
	six.sin6_family = AF_INET6;
	check(socket_addresses::endpoint_of(reinterpret_cast<sockaddr *>(&six), sizeof(six)).error() == EAFNOSUPPORT,
		"endpoint_of: IPv6");
	sockaddr unspecified{};
	unspecified.sa_family = AF_UNSPEC;
	check(socket_addresses::is_unspecified(&unspecified, sizeof(unspecified))
			&& !socket_addresses::is_unspecified(reinterpret_cast<sockaddr *>(&in), sizeof(in)),
		"is_unspecified");

	sockaddr_storage storage{};
	socklen_t length = sizeof(storage);
	socket_addresses::fill(*endpoint, reinterpret_cast<sockaddr *>(&storage), &length);
	check(length == sizeof(sockaddr_in) && std::memcmp(&storage, &in, sizeof(in)) == 0, "fill: back to the same sockaddr_in");
	unsigned char small[4] = {0xEE, 0xEE, 0xEE, 0xEE};
	length = 2;
	socket_addresses::fill(*endpoint, reinterpret_cast<sockaddr *>(small), &length);
	check(length == sizeof(sockaddr_in) && small[2] == 0xEE, "fill: cut to the given length, the full length reported");
}

void test_errors()
{
	namespace socket_errors = qos::posix::socket_errors;
	check(socket_errors::of(netsockets::SendResult::SENT) == 0, "errors: sent");
	check(socket_errors::of(netsockets::SendResult::TOO_BIG) == EMSGSIZE, "errors: too big");
	check(socket_errors::of(netsockets::SendResult::NO_NEIGHBOUR) == EHOSTUNREACH, "errors: no neighbour");
	check(socket_errors::of(netsockets::StreamError::REFUSED) == ECONNREFUSED, "errors: refused");
	check(socket_errors::of(netsockets::StreamError::RESET) == ECONNRESET, "errors: reset");
	check(socket_errors::of(netsockets::StreamError::TIMED_OUT) == EAGAIN, "errors: a wait ran out");
	check(socket_errors::of_connect(netsockets::StreamError::TIMED_OUT) == ETIMEDOUT, "errors: connect timed out");
	check(socket_errors::of(netsockets::StreamError::ADDRESS_IN_USE) == EADDRINUSE, "errors: address in use");
	check(socket_errors::of_listen(netsockets::StreamError::NO_INTERFACE) == EADDRNOTAVAIL, "errors: listen, not this host's");
	check(socket_errors::of_listen(netsockets::StreamError::ADDRESS_IN_USE) == EADDRINUSE, "errors: listen, port taken");
	check(socket_errors::of(netsockets::ReceiveError::TIMED_OUT) == EAGAIN, "errors: receive timed out");
}

} // namespace

int main()
{
	test_addresses();
	test_errors();
	std::printf("sockets: %d checks, %d failed\n", checks, failed);
	return failed;
}
