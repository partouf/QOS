// Applying the settings file (see configuration.h)
#include "configuration.h"
#include "settings_file.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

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

std::string_view text_of(const settings_file::Error error)
{
	switch (error) {
	case settings_file::Error::MISSING_WORDS:
		return "expected: driver device address/prefix [gateway address]";
	case settings_file::Error::BAD_DRIVER:
		return "the driver name is too long";
	case settings_file::Error::BAD_DEVICE:
		return "the device isn't a number";
	case settings_file::Error::BAD_ADDRESS:
		return "the address isn't a.b.c.d/prefix";
	case settings_file::Error::BAD_PREFIX:
		return "the prefix isn't 0-32";
	case settings_file::Error::BAD_GATEWAY:
		return "the gateway isn't a.b.c.d";
	case settings_file::Error::UNEXPECTED_WORD:
		return "unexpected words after the address";
	}
	return "unreadable";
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

void print_problem(const std::uint32_t line_number, const std::string_view problem, const std::string_view path = PATH)
{
	std::string line = "netstack: ";
	line += path;
	line += " line ";
	append_number(line, line_number);
	line += ": ";
	line += problem;
	line += '\n';
	debug::print(line);
}

std::string_view text_of(const tcp::SettingError error)
{
	switch (error) {
	case tcp::SettingError::UNKNOWN_NAME:
		return "no setting is called ";
	case tcp::SettingError::MISSING_VALUE:
		return "no value for ";
	case tcp::SettingError::NOT_A_NUMBER:
		return "not a number for ";
	case tcp::SettingError::OUT_OF_RANGE:
		return "out of range for ";
	case tcp::SettingError::CONTRADICTS:
		return "contradicts another setting, the default stays for ";
	case tcp::SettingError::UNEXPECTED_WORD:
		return "more than a value for ";
	}
	return "unreadable: ";
}

// The whole file's text; nothing if it isn't there (or can't be read: said)
std::optional<std::string> text_of_file(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string text(size, '\0');
	if (fs::read(path, 0, std::span<char>{text.data(), text.size()}) != size) {
		print_problem(0, "can't be read", path);
		return std::nullopt;
	}
	return text;
}

} // namespace netstack::configuration::detail

namespace netstack::configuration {

void apply_settings_file(Interfaces &interfaces)
{
	namespace detail = netstack::configuration::detail;
	const auto text = detail::text_of_file(PATH);
	if (!text) {
		return;
	}
	std::string_view rest = *text;
	for (std::uint32_t line_number = 1; !rest.empty(); ++line_number) {
		const auto entry = settings_file::read_line(settings_file::next_line(rest));
		if (!entry) {
			detail::print_problem(line_number, detail::text_of(entry.error()));
			continue;
		}
		if (!*entry) {
			continue;
		}
		const auto &found = **entry;
		const auto gateway = found.gateway == ipv4::ANY ? std::nullopt : std::optional{found.gateway};
		const auto added = interfaces.add_address(found.driver, found.device,
			{.address = found.address, .prefix_length = found.prefix_length}, gateway);
		if (added != Interfaces::AddResult::ADDED) {
			detail::print_problem(line_number, detail::text_of(added));
			continue;
		}
		detail::print_entry(found);
	}
}

} // namespace netstack::configuration

namespace netstack::configuration {

tcp::TcpSettings read_tcp_settings()
{
	namespace detail = netstack::configuration::detail;
	const auto text = detail::text_of_file(TCP_PATH);
	if (!text) {
		return tcp::TcpSettings{};
	}
	const auto read = tcp::read_settings(*text);
	for (const auto &problem : read.problems) {
		std::string what{detail::text_of(problem.error)};
		what += problem.name;
		detail::print_problem(problem.line, what, TCP_PATH);
	}
	// "netstack: tcp: mss 1200, time_wait 1000 (the rest as by default)"
	const tcp::TcpSettings defaults;
	std::string line = "netstack: tcp:";
	bool differs = false;
	for (const auto &setting : tcp::setting_descriptions()) {
		if (read.settings.*setting.member != defaults.*setting.member) {
			line += differs ? ", " : " ";
			line += setting.name;
			line += ' ';
			detail::append_number(line, read.settings.*setting.member);
			differs = true;
		}
	}
	if (differs) {
		line += " (the rest as by default)\n";
		debug::print(line);
	}
	return read.settings;
}

} // namespace netstack::configuration
