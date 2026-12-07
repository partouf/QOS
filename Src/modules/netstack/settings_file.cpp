// The network settings file (see settings_file.h)
#include "settings_file.h"

#include <charconv>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

namespace netstack::settings_file::detail {

constexpr std::string_view GATEWAY = "gateway";
constexpr std::uint32_t MAX_PREFIX = 32;

bool is_space(const char c)
{
	return c == ' ' || c == '\t';
}

// The next word of rest (rest keeps what follows); empty at the end
std::string_view next_word(std::string_view &rest)
{
	while (!rest.empty() && is_space(rest.front())) {
		rest.remove_prefix(1);
	}
	std::size_t length = 0;
	while (length < rest.size() && !is_space(rest[length])) {
		++length;
	}
	const auto word = rest.substr(0, length);
	rest.remove_prefix(length);
	return word;
}

template <typename Number>
std::optional<Number> number_of(const std::string_view text)
{
	Number value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

} // namespace netstack::settings_file::detail

namespace netstack::settings_file {

std::string_view next_line(std::string_view &rest)
{
	const auto end = rest.find('\n');
	auto line = rest.substr(0, end);
	rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
	if (!line.empty() && line.back() == '\r') {
		line.remove_suffix(1);
	}
	return line;
}

std::expected<std::optional<Entry>, Error> read_line(std::string_view line)
{
	namespace detail = netstack::settings_file::detail;
	if (const auto comment = line.find('#'); comment != std::string_view::npos) {
		line = line.substr(0, comment);
	}
	auto rest = line;
	const auto driver = detail::next_word(rest);
	if (driver.empty()) {
		return std::optional<Entry>{};
	}
	const auto device_word = detail::next_word(rest);
	const auto address_word = detail::next_word(rest);
	if (address_word.empty()) {
		return std::unexpected(Error::MISSING_WORDS);
	}
	if (driver.size() > MAX_DRIVER_NAME) {
		return std::unexpected(Error::BAD_DRIVER);
	}
	const auto device = detail::number_of<std::uint32_t>(device_word);
	if (!device) {
		return std::unexpected(Error::BAD_DEVICE);
	}
	const auto slash = address_word.find('/');
	if (slash == std::string_view::npos) {
		return std::unexpected(Error::BAD_ADDRESS);
	}
	const auto address = ipv4::parse_address(address_word.substr(0, slash));
	if (!address) {
		return std::unexpected(Error::BAD_ADDRESS);
	}
	const auto prefix = detail::number_of<std::uint8_t>(address_word.substr(slash + 1));
	if (!prefix || *prefix > detail::MAX_PREFIX) {
		return std::unexpected(Error::BAD_PREFIX);
	}
	Entry entry{.driver = driver, .device = *device, .address = *address, .prefix_length = *prefix, .gateway = ipv4::ANY};
	auto word = detail::next_word(rest);
	if (word == detail::GATEWAY) {
		const auto gateway = ipv4::parse_address(detail::next_word(rest));
		if (!gateway) {
			return std::unexpected(Error::BAD_GATEWAY);
		}
		entry.gateway = *gateway;
		word = detail::next_word(rest);
	}
	if (!word.empty()) {
		return std::unexpected(Error::UNEXPECTED_WORD);
	}
	return entry;
}

} // namespace netstack::settings_file
