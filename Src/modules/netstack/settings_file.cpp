// The network settings file (see settings_file.h)
#include "settings_file.h"
#include "ip/ipv4.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace netstack::settings_file::detail {

constexpr std::uint32_t MAX_PREFIX = 32;

// The next word as "address/prefix" into entry
void read_address(qos::config::Reader &file, Entry &entry)
{
	const auto word = file.word();
	const auto slash = word.find('/');
	const auto address = ipv4::parse_address(word.substr(0, slash));
	const auto prefix = slash != word.npos ? qos::config::number_in(word.substr(slash + 1)) : std::nullopt;
	if (!address || !prefix || *prefix < 0 || *prefix > MAX_PREFIX) {
		file.refuse("after the device comes a.b.c.d/prefix, the prefix 0 to 32");
		return;
	}
	entry.address = *address;
	entry.prefix_length = static_cast<std::uint8_t>(*prefix);
}

void read_gateway(qos::config::Reader &file, Entry &entry)
{
	const auto word = file.word();
	if (word.empty()) {
		return;	// none
	}
	const auto address = word == "gateway" ? ipv4::parse_address(file.word()) : std::nullopt;
	if (!address) {
		file.refuse("after the address only comes: gateway a.b.c.d");
		return;
	}
	entry.gateway = *address;
}

} // namespace netstack::settings_file::detail

namespace netstack::settings_file {

std::vector<Entry> read_entries(qos::config::Reader &file)
{
	constexpr std::uint32_t MOST_DEVICE = 255;
	std::vector<Entry> entries;
	while (file.next_line()) {
		Entry entry{.line = file.line(), .driver = file.word(), .device = 0, .address = ipv4::ANY, .prefix_length = 0,
			.gateway = ipv4::ANY};
		if (entry.driver.size() > MAX_DRIVER_NAME) {
			file.refuse("the driver's name is too long");
		}
		entry.device = file.number(0u, MOST_DEVICE);
		detail::read_address(file, entry);
		detail::read_gateway(file, entry);
		if (file.is_line_good()) {
			entries.push_back(entry);
		}
	}
	return entries;
}

} // namespace netstack::settings_file
