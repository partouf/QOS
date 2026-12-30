#include "network_text.h"

#include <charconv>

namespace installer::network_text::detail {

constexpr std::uint32_t LONGEST_PREFIX = 30;	// /31 and /32 have no room for a gateway of their own
constexpr std::uint8_t LOOPBACK = 127;
constexpr std::uint8_t FIRST_MULTICAST = 224;

std::uint32_t mask_of(const std::uint32_t prefix_length)
{
	return ~std::uint32_t{0} << (32 - prefix_length);
}

} // namespace installer::network_text::detail

namespace installer::network_text {

std::optional<AddressOnNetwork> address_in(const std::string_view text)
{
	const auto slash = text.find('/');
	const auto address = netstack::ipv4::parse_address(text.substr(0, slash));
	if (!address || slash == text.npos) {
		return std::nullopt;
	}
	const auto prefix = text.substr(slash + 1);
	const auto *const end = prefix.data() + prefix.size();
	std::uint32_t length = 0;
	const auto [last, error] = std::from_chars(prefix.data(), end, length);
	if (error != std::errc{} || last != end || length == 0 || length > detail::LONGEST_PREFIX) {
		return std::nullopt;
	}
	const auto host = address->value() & ~detail::mask_of(length);
	const auto first = address->octet(0);
	if (host == 0 || host == ~detail::mask_of(length) || first == 0 || first == detail::LOOPBACK || first >= detail::FIRST_MULTICAST) {
		return std::nullopt;
	}
	return AddressOnNetwork{*address, length};
}

bool is_on_network(const AddressOnNetwork &network, const netstack::ipv4::Address other)
{
	return ((network.address.value() ^ other.value()) & detail::mask_of(network.prefix_length)) == 0;
}

netstack::ipv4::Address first_of(const AddressOnNetwork &network)
{
	return netstack::ipv4::Address::from_value((network.address.value() & detail::mask_of(network.prefix_length)) + 1);
}

std::string text_of(const netstack::ipv4::Address address)
{
	std::string text;
	for (std::uint32_t i = 0; i < 4; ++i) {
		text += (i == 0 ? "" : ".") + std::to_string(address.octet(i));
	}
	return text;
}

std::string network_conf(const Settings &settings)
{
	return "# The network interfaces (read by the module netstack when it starts):\n"
		"#   driver device address/prefix [gateway address]\n"
		+ settings.driver + ' ' + std::to_string(settings.number) + ' ' + text_of(settings.address.address) + '/'
		+ std::to_string(settings.address.prefix_length) + " gateway " + text_of(settings.gateway) + "\n"
		"# This machine itself (the module netstack's loopback device):\n"
		"loopback 0 127.0.0.1/8\n";
}

std::string resolv_conf(const Settings &settings)
{
	return "nameserver " + text_of(settings.nameserver) + "\n";
}

} // namespace installer::network_text
