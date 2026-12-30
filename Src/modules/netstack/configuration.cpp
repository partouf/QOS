// Applying the settings file (see configuration.h)
#include "configuration.h"
#include "settings_file.h"
#include "qos/config_file.h"
#include "qos/modules/debug.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace netstack::configuration::detail {

void append_number(std::string &text, const std::uint32_t value)
{
	char digits[10];
	const auto [end, error] = std::to_chars(digits, digits + sizeof(digits), value);
	text.append(digits, end);
}

void append_address(std::string &text, const ipv4::Address address)
{
	for (std::uint32_t i = 0; i < 4; ++i) {
		if (i != 0) {
			text += '.';
		}
		append_number(text, address.octet(i));
	}
}

std::string_view text_of(const Interfaces::AddResult result)
{
	switch (result) {
	case Interfaces::AddResult::ADDED:
		break;
	case Interfaces::AddResult::BAD_DRIVER:
		return "the driver name is too long";
	case Interfaces::AddResult::NO_ROOM:
		return "no room for another interface";
	case Interfaces::AddResult::TOO_MANY_ADDRESSES:
		return "the device has as many addresses as it can";
	case Interfaces::AddResult::OTHER_GATEWAY:
		return "the device has another gateway already";
	}
	return "added";
}

// "netstack: e1000 0 10.0.2.15/24 gateway 10.0.2.2"
void print_entry(const settings_file::Entry &entry)
{
	std::string line = "netstack: ";
	line += entry.driver;
	line += ' ';
	append_number(line, entry.device);
	line += ' ';
	append_address(line, entry.address);
	line += '/';
	append_number(line, entry.prefix_length);
	if (entry.gateway != ipv4::ANY) {
		line += " gateway ";
		append_address(line, entry.gateway);
	}
	line += '\n';
	debug::print(line);
}

} // namespace netstack::configuration::detail

namespace netstack::configuration {

bool apply_settings_file(Interfaces &interfaces)
{
	namespace detail = netstack::configuration::detail;
	const auto text = qos::config::load(PATH);
	if (!text) {
		return false;
	}
	qos::config::Reader file{*text};
	const auto entries = settings_file::read_entries(file);
	std::vector<Interfaces::NewAddress> addresses;
	for (const auto &entry : entries) {
		addresses.push_back({.driver = entry.driver, .number = entry.device,
			.setting = {.address = entry.address, .prefix_length = entry.prefix_length},
			.gateway = entry.gateway == ipv4::ANY ? std::nullopt : std::optional{entry.gateway},
			.result = Interfaces::AddResult::ADDED});
	}
	interfaces.replace(addresses);
	for (std::size_t i = 0; i < entries.size(); ++i) {
		if (addresses[i].result != Interfaces::AddResult::ADDED) {
			file.refuse_line(entries[i].line, std::string{detail::text_of(addresses[i].result)});
			continue;
		}
		detail::print_entry(entries[i]);
	}
	qos::config::print_problems(PATH, file.problems());
	return file.problems().empty();
}

} // namespace netstack::configuration

namespace netstack::configuration {

tcp::TcpSettings read_tcp_settings()
{
	namespace detail = netstack::configuration::detail;
	const auto text = qos::config::load(TCP_PATH);
	if (!text) {
		return tcp::TcpSettings{};
	}
	qos::config::Reader file{*text};
	const auto settings = tcp::read_settings(file);
	qos::config::print_problems(TCP_PATH, file.problems());
	// "netstack: tcp: mss 1200, time_wait 1000 (the rest as by default)"
	const tcp::TcpSettings defaults;
	std::string line = "netstack: tcp:";
	bool differs = false;
	for (const auto &setting : tcp::setting_descriptions()) {
		if (settings.*setting.member != defaults.*setting.member) {
			line += differs ? ", " : " ";
			line += setting.name;
			line += ' ';
			detail::append_number(line, settings.*setting.member);
			differs = true;
		}
	}
	if (differs) {
		line += " (the rest as by default)\n";
		debug::print(line);
	}
	return settings;
}

} // namespace netstack::configuration
