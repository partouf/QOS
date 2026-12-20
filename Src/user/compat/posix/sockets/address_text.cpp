// Addresses as text and back (see address_text.h)
#include "sockets/address_text.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qos::posix::address_text::detail {

constexpr std::size_t IPV6_GROUPS = 8;

bool is_digit(const char c)
{
	return c >= '0' && c <= '9';
}

int hex_value(const char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

// One number of inet_aton's forms: decimal, 0... octal, 0x... hex
std::optional<std::uint32_t> classic_number(std::string_view text)
{
	if (text.empty()) {
		return std::nullopt;
	}
	int base = 10;
	if (text.size() > 1 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
		base = 16;
		text.remove_prefix(2);
	} else if (text.size() > 1 && text[0] == '0') {
		base = 8;
		text.remove_prefix(1);
	}
	if (text.empty()) {
		return base == 16 ? std::nullopt : std::optional<std::uint32_t>{0};	// "0x" alone is no number; "0" is
	}
	std::uint32_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

// Append text to out at length; false if it doesn't fit (with the '\0')
bool append(std::span<char> out, std::size_t &length, const std::string_view text)
{
	if (length + text.size() + 1 > out.size()) {
		return false;
	}
	for (const char c : text) {
		out[length++] = c;
	}
	out[length] = '\0';
	return true;
}

bool append_number(std::span<char> out, std::size_t &length, const std::uint32_t value, const int base)
{
	char digits[10];
	const auto [end, error] = std::to_chars(digits, digits + sizeof(digits), value, base);
	return append(out, length, std::string_view{digits, static_cast<std::size_t>(end - digits)});
}

} // namespace qos::posix::address_text::detail

namespace qos::posix::address_text {

std::optional<Ipv4> parse_ipv4(std::string_view text)
{
	namespace detail = qos::posix::address_text::detail;
	Ipv4 address{};
	for (std::size_t part = 0; part < address.size(); ++part) {
		const auto dot = text.find('.');
		const bool is_last = part + 1 == address.size();
		if (is_last != (dot == std::string_view::npos)) {
			return std::nullopt;
		}
		const auto number = text.substr(0, dot);
		if (number.empty() || number.size() > 3 || (number.size() > 1 && number[0] == '0')) {
			return std::nullopt;
		}
		std::uint32_t value = 0;
		for (const char c : number) {
			if (!detail::is_digit(c)) {
				return std::nullopt;
			}
			value = value * 10 + static_cast<std::uint32_t>(c - '0');
		}
		if (value > 255) {
			return std::nullopt;
		}
		address[part] = static_cast<std::uint8_t>(value);
		text = is_last ? std::string_view{} : text.substr(dot + 1);
	}
	return address;
}

std::optional<Ipv4> parse_ipv4_classic(const std::string_view text)
{
	namespace detail = qos::posix::address_text::detail;
	std::uint32_t parts[4];
	std::size_t count = 0;
	// as inet_aton: anything after a space is ignored
	std::string_view rest = text.substr(0, text.find_first_of(" \t\n\v\f\r"));
	for (;;) {
		if (count == 4) {
			return std::nullopt;
		}
		const auto dot = rest.find('.');
		const auto value = detail::classic_number(rest.substr(0, dot));
		if (!value) {
			return std::nullopt;
		}
		parts[count++] = *value;
		if (dot == std::string_view::npos) {
			break;
		}
		rest = rest.substr(dot + 1);
	}
	// every part but the last one byte; the last fills what is left
	for (std::size_t i = 0; i + 1 < count; ++i) {
		if (parts[i] > 0xFF) {
			return std::nullopt;
		}
	}
	const std::uint32_t last_limit = count == 1 ? 0xFFFFFFFF : (1u << (8 * (5 - count))) - 1;
	if (parts[count - 1] > last_limit) {
		return std::nullopt;
	}
	std::uint32_t value = parts[count - 1];
	for (std::size_t i = 0; i + 1 < count; ++i) {
		value |= parts[i] << (8 * (3 - i));
	}
	return Ipv4{static_cast<std::uint8_t>(value >> 24), static_cast<std::uint8_t>(value >> 16),
		static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value)};
}

std::optional<Ipv6> parse_ipv6(const std::string_view text)
{
	namespace detail = qos::posix::address_text::detail;
	std::array<std::uint16_t, detail::IPV6_GROUPS> groups{};
	std::size_t count = 0;
	std::optional<std::size_t> gap;	// where "::" stands, in groups
	std::size_t position = 0;
	if (text.starts_with("::")) {
		gap = 0;
		position = 2;
		if (text.size() == 2) {
			return Ipv6{};
		}
	} else if (text.starts_with(":")) {
		return std::nullopt;
	}
	while (position < text.size()) {
		const auto rest = text.substr(position);
		const auto colon = rest.find(':');
		const auto group = rest.substr(0, colon);
		if (group.find('.') != std::string_view::npos) {
			// an IPv4 tail: the last two groups, nothing after it
			const auto tail = parse_ipv4(rest);
			if (!tail || count + 2 > detail::IPV6_GROUPS) {
				return std::nullopt;
			}
			groups[count++] = static_cast<std::uint16_t>((*tail)[0] << 8 | (*tail)[1]);
			groups[count++] = static_cast<std::uint16_t>((*tail)[2] << 8 | (*tail)[3]);
			position = text.size();
			break;
		}
		if (group.empty() || group.size() > 4 || count == detail::IPV6_GROUPS) {
			return std::nullopt;
		}
		std::uint16_t value = 0;
		for (const char c : group) {
			const int digit = detail::hex_value(c);
			if (digit < 0) {
				return std::nullopt;
			}
			value = static_cast<std::uint16_t>(value << 4 | digit);
		}
		groups[count++] = value;
		if (colon == std::string_view::npos) {
			position = text.size();
			break;
		}
		position += colon + 1;
		if (position < text.size() && text[position] == ':') {
			if (gap) {
				return std::nullopt;	// "::" twice
			}
			gap = count;
			++position;
		} else if (position == text.size()) {
			return std::nullopt;	// a single ':' at the end
		}
	}
	if (gap) {
		if (count == detail::IPV6_GROUPS) {
			return std::nullopt;	// "::" must stand for at least one group
		}
		const auto moved = count - *gap;
		for (std::size_t i = 0; i < moved; ++i) {
			groups[detail::IPV6_GROUPS - 1 - i] = groups[count - 1 - i];
		}
		for (std::size_t i = *gap; i < detail::IPV6_GROUPS - moved; ++i) {
			groups[i] = 0;
		}
	} else if (count != detail::IPV6_GROUPS) {
		return std::nullopt;
	}
	Ipv6 address{};
	for (std::size_t i = 0; i < detail::IPV6_GROUPS; ++i) {
		address[2 * i] = static_cast<std::uint8_t>(groups[i] >> 8);
		address[2 * i + 1] = static_cast<std::uint8_t>(groups[i]);
	}
	return address;
}

std::optional<std::size_t> format_ipv4(const Ipv4 &address, const std::span<char> out)
{
	namespace detail = qos::posix::address_text::detail;
	std::size_t length = 0;
	for (std::size_t i = 0; i < address.size(); ++i) {
		if ((i != 0 && !detail::append(out, length, ".")) || !detail::append_number(out, length, address[i], 10)) {
			return std::nullopt;
		}
	}
	return length;
}

std::optional<std::size_t> format_ipv6(const Ipv6 &address, const std::span<char> out)
{
	namespace detail = qos::posix::address_text::detail;
	std::array<std::uint16_t, detail::IPV6_GROUPS> groups{};
	for (std::size_t i = 0; i < detail::IPV6_GROUPS; ++i) {
		groups[i] = static_cast<std::uint16_t>(address[2 * i] << 8 | address[2 * i + 1]);
	}
	// the longest run of zero groups (the first of equal ones), if at least two
	std::size_t best_start = detail::IPV6_GROUPS;
	std::size_t best_length = 0;
	for (std::size_t i = 0; i < detail::IPV6_GROUPS;) {
		if (groups[i] != 0) {
			++i;
			continue;
		}
		std::size_t end = i;
		while (end < detail::IPV6_GROUPS && groups[end] == 0) {
			++end;
		}
		if (end - i > best_length) {
			best_start = i;
			best_length = end - i;
		}
		i = end;
	}
	if (best_length < 2) {
		best_start = detail::IPV6_GROUPS;
		best_length = 0;
	}
	std::size_t length = 0;
	if (out.empty()) {
		return std::nullopt;
	}
	out[0] = '\0';
	// an IPv4 tail as Linux writes one: IPv4-compatible (::a.b.c.d) or
	// IPv4-mapped (::ffff:a.b.c.d)
	const bool has_ipv4_tail = best_start == 0 && (best_length == 6 || (best_length == 5 && groups[5] == 0xFFFF));
	for (std::size_t i = 0; i < detail::IPV6_GROUPS; ++i) {
		if (i == best_start) {
			if (!detail::append(out, length, "::")) {
				return std::nullopt;
			}
			i += best_length - 1;
			continue;
		}
		if (i != 0 && i != best_start + best_length && !detail::append(out, length, ":")) {
			return std::nullopt;
		}
		if (i == 6 && has_ipv4_tail) {
			char tail[16];
			return format_ipv4({address[12], address[13], address[14], address[15]}, tail)
					&& detail::append(out, length, tail)
				? std::optional<std::size_t>{length}
				: std::nullopt;
		}
		if (!detail::append_number(out, length, groups[i], 16)) {
			return std::nullopt;
		}
	}
	return length;
}

} // namespace qos::posix::address_text
