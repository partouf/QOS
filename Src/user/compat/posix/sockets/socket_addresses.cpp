// Socket addresses both ways (see socket_addresses.h)
#include "sockets/socket_addresses.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <cstring>
#include <expected>

namespace qos::posix::socket_addresses {

std::expected<netsockets::Endpoint, int> endpoint_of(const sockaddr *address, const socklen_t length)
{
	if (address == nullptr) {
		return std::unexpected(EFAULT);
	}
	if (length < sizeof(sockaddr_in)) {
		return std::unexpected(EINVAL);
	}
	sockaddr_in in;
	std::memcpy(&in, address, sizeof(in));
	if (in.sin_family != AF_INET) {
		return std::unexpected(EAFNOSUPPORT);
	}
	netsockets::Endpoint endpoint{};
	std::memcpy(endpoint.address.octets, &in.sin_addr.s_addr, sizeof(endpoint.address.octets));
	endpoint.port = ntohs(in.sin_port);
	return endpoint;
}

bool is_unspecified(const sockaddr *address, const socklen_t length)
{
	return address != nullptr && length >= sizeof(sa_family_t) && address->sa_family == AF_UNSPEC;
}

void fill(const netsockets::Endpoint &endpoint, sockaddr *address, socklen_t *length)
{
	if (address == nullptr || length == nullptr) {
		return;
	}
	sockaddr_in in{};
	in.sin_family = AF_INET;
	in.sin_port = htons(endpoint.port);
	std::memcpy(&in.sin_addr.s_addr, endpoint.address.octets, sizeof(endpoint.address.octets));
	std::memcpy(address, &in, std::min<std::size_t>(*length, sizeof(in)));
	*length = sizeof(in);
}

} // namespace qos::posix::socket_addresses
