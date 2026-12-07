// TCP's settings and their file (see tcp_settings.h)
#include "tcp_settings.h"
#include "settings_file.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace netstack::tcp::detail {

constexpr SettingDescription DESCRIPTIONS[] = {
	{"connect_timeout", &TcpSettings::connect_timeout, 1000, 600000},
	{"syn_retries", &TcpSettings::syn_retries, 0, 20},
	{"handshake_timeout", &TcpSettings::handshake_timeout, 1000, 600000},
	{"initial_rto", &TcpSettings::initial_rto, 10, 60000},
	{"min_rto", &TcpSettings::min_rto, 10, 60000},
	{"max_rto", &TcpSettings::max_rto, 100, 600000},
	{"syn_retry_rto", &TcpSettings::syn_retry_rto, 10, 600000},
	{"retransmit_timeout", &TcpSettings::retransmit_timeout, 1000, 3600000},
	{"retransmit_warn", &TcpSettings::retransmit_warn, 1, 50},
	{"initial_window", &TcpSettings::initial_window, 1, 10},
	{"mss", &TcpSettings::mss, 64, 1460},			// 1460: an Ethernet frame less the IPv4 and TCP headers
	{"default_peer_mss", &TcpSettings::default_peer_mss, 64, 1460},
	{"ack_every", &TcpSettings::ack_every, 1, 16},
	{"duplicate_acks", &TcpSettings::duplicate_acks, 1, 16},
	{"send_buffer", &TcpSettings::send_buffer, 512, 65535},	// no window scaling
	{"receive_buffer", &TcpSettings::receive_buffer, 512, 65535},
	{"zero_window_probe", &TcpSettings::zero_window_probe, 10, 600000},
	{"time_wait", &TcpSettings::time_wait, 0, 600000},
	{"max_connections", &TcpSettings::max_connections, 1, 255},	// a connection's number holds the slot in 8 bits
	{"default_backlog", &TcpSettings::default_backlog, 1, 64},	// a listener's queue
};
constexpr std::uint32_t SETTING_COUNT = sizeof(DESCRIPTIONS) / sizeof(DESCRIPTIONS[0]);

// smaller <= larger
struct Relation {
	std::uint32_t TcpSettings::*smaller;
	std::uint32_t TcpSettings::*larger;
};

constexpr Relation RELATIONS[] = {
	{&TcpSettings::min_rto, &TcpSettings::max_rto},
	{&TcpSettings::min_rto, &TcpSettings::initial_rto},
	{&TcpSettings::initial_rto, &TcpSettings::max_rto},
	{&TcpSettings::min_rto, &TcpSettings::syn_retry_rto},
	{&TcpSettings::syn_retry_rto, &TcpSettings::max_rto},
	{&TcpSettings::zero_window_probe, &TcpSettings::max_rto},
	{&TcpSettings::default_backlog, &TcpSettings::max_connections},
};

std::uint32_t index_of(std::uint32_t TcpSettings::*member)
{
	for (std::uint32_t i = 0; i < SETTING_COUNT; ++i) {
		if (DESCRIPTIONS[i].member == member) {
			return i;
		}
	}
	return 0;
}

const SettingDescription *description_of(const std::string_view name)
{
	for (const auto &description : DESCRIPTIONS) {
		if (description.name == name) {
			return &description;
		}
	}
	return nullptr;
}

std::optional<std::uint32_t> number_of(const std::string_view text)
{
	std::uint32_t value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

// The first relation the settings break, nullptr if none
const Relation *broken_relation(const TcpSettings &settings)
{
	for (const auto &relation : RELATIONS) {
		if (settings.*relation.smaller > settings.*relation.larger) {
			return &relation;
		}
	}
	return nullptr;
}

} // namespace netstack::tcp::detail

namespace netstack::tcp {

std::span<const SettingDescription> setting_descriptions()
{
	return netstack::tcp::detail::DESCRIPTIONS;
}

bool is_consistent(const TcpSettings &settings)
{
	namespace detail = netstack::tcp::detail;
	for (const auto &description : detail::DESCRIPTIONS) {
		const auto value = settings.*description.member;
		if (value < description.min || value > description.max) {
			return false;
		}
	}
	return detail::broken_relation(settings) == nullptr;
}

SettingsRead read_settings(const std::string_view text)
{
	namespace detail = netstack::tcp::detail;
	SettingsRead read;
	// where each setting was set (line 0: not in the file), as named there
	std::array<std::uint32_t, detail::SETTING_COUNT> set_on_line{};
	std::array<std::string_view, detail::SETTING_COUNT> set_as{};
	auto rest = text;
	for (std::uint32_t line_number = 1; !rest.empty(); ++line_number) {
		auto line = settings_file::next_line(rest);
		if (const auto comment = line.find('#'); comment != std::string_view::npos) {
			line = line.substr(0, comment);
		}
		const auto name = settings_file::next_word(line);
		if (name.empty()) {
			continue;
		}
		const auto problem = [&](const SettingError error) {
			read.problems.push_back({.line = line_number, .error = error, .name = name});
		};
		const auto *description = detail::description_of(name);
		if (description == nullptr) {
			problem(SettingError::UNKNOWN_NAME);
			continue;
		}
		const auto value_word = settings_file::next_word(line);
		if (value_word.empty()) {
			problem(SettingError::MISSING_VALUE);
			continue;
		}
		const auto value = detail::number_of(value_word);
		if (!value) {
			problem(SettingError::NOT_A_NUMBER);
			continue;
		}
		if (*value < description->min || *value > description->max) {
			problem(SettingError::OUT_OF_RANGE);
			continue;
		}
		if (!settings_file::next_word(line).empty()) {
			problem(SettingError::UNEXPECTED_WORD);
			continue;
		}
		read.settings.*description->member = *value;
		const auto index = static_cast<std::uint32_t>(description - detail::DESCRIPTIONS);
		set_on_line[index] = line_number;
		set_as[index] = name;
	}
	// the defaults agree with each other: undoing what the file set ends every contradiction
	const TcpSettings defaults;
	while (const auto *relation = detail::broken_relation(read.settings)) {
		const auto smaller = detail::index_of(relation->smaller);
		const auto larger = detail::index_of(relation->larger);
		const auto undone = set_on_line[smaller] > set_on_line[larger] ? smaller : larger;
		if (set_on_line[undone] == 0) {
			break;	// not the file's doing (can't happen with consistent defaults)
		}
		const auto member = detail::DESCRIPTIONS[undone].member;
		read.settings.*member = defaults.*member;
		read.problems.push_back({.line = set_on_line[undone], .error = SettingError::CONTRADICTS, .name = set_as[undone]});
		set_on_line[undone] = 0;
	}
	std::stable_sort(read.problems.begin(), read.problems.end(),
		[](const SettingProblem &a, const SettingProblem &b) { return a.line < b.line; });
	return read;
}

} // namespace netstack::tcp
