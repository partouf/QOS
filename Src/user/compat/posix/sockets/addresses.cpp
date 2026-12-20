// Addresses as text and back (<arpa/inet.h>): inet_pton, inet_ntop and the
// older inet_aton, inet_addr, inet_ntoa, on address_text.h; and IPv6's
// constant addresses (<netinet/in.h>).
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>

#include "sockets/address_text.h"

#include <cstring>
#include <span>
#include <string_view>

extern "C" {
const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;
}

namespace qos::posix::addresses::detail {

qos::posix::address_text::Ipv4 octets_of(const in_addr address)
{
	qos::posix::address_text::Ipv4 octets;
	std::memcpy(octets.data(), &address.s_addr, octets.size());	// s_addr is in network order
	return octets;
}

in_addr address_of(const qos::posix::address_text::Ipv4 &octets)
{
	in_addr address;
	std::memcpy(&address.s_addr, octets.data(), octets.size());
	return address;
}

constinit char ntoa_text[INET_ADDRSTRLEN];

} // namespace qos::posix::addresses::detail

int inet_pton(const int af, const char *__restrict src, void *__restrict dst)
{
	namespace address_text = qos::posix::address_text;
	if (af == AF_INET) {
		const auto octets = address_text::parse_ipv4(src);
		if (octets) {
			std::memcpy(dst, octets->data(), octets->size());
		}
		return octets ? 1 : 0;
	}
	if (af == AF_INET6) {
		const auto bytes = address_text::parse_ipv6(src);
		if (bytes) {
			std::memcpy(dst, bytes->data(), bytes->size());
		}
		return bytes ? 1 : 0;
	}
	errno = EAFNOSUPPORT;
	return -1;
}

const char *inet_ntop(const int af, const void *__restrict src, char *__restrict dst, const socklen_t size)
{
	namespace address_text = qos::posix::address_text;
	const std::span<char> out{dst, size};
	if (af == AF_INET) {
		address_text::Ipv4 octets;
		std::memcpy(octets.data(), src, octets.size());
		if (address_text::format_ipv4(octets, out)) {
			return dst;
		}
	} else if (af == AF_INET6) {
		address_text::Ipv6 bytes;
		std::memcpy(bytes.data(), src, bytes.size());
		if (address_text::format_ipv6(bytes, out)) {
			return dst;
		}
	} else {
		errno = EAFNOSUPPORT;
		return nullptr;
	}
	errno = ENOSPC;
	return nullptr;
}

int inet_aton(const char *src, struct in_addr *dst)
{
	namespace detail = qos::posix::addresses::detail;
	const auto octets = qos::posix::address_text::parse_ipv4_classic(src);
	if (!octets) {
		return 0;
	}
	if (dst != nullptr) {
		*dst = detail::address_of(*octets);
	}
	return 1;
}

in_addr_t inet_addr(const char *src)
{
	in_addr address;
	return inet_aton(src, &address) ? address.s_addr : INADDR_NONE;
}

char *inet_ntoa(const struct in_addr address)
{
	namespace detail = qos::posix::addresses::detail;
	(void)qos::posix::address_text::format_ipv4(detail::octets_of(address), detail::ntoa_text);	// always fits
	return detail::ntoa_text;
}
