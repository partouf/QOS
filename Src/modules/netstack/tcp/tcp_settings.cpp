// TCP's settings and their file (see tcp_settings.h)
#include "tcp/tcp_settings.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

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
	{"send_buffer", &TcpSettings::send_buffer, 512, MAX_BUFFER},
	{"receive_buffer", &TcpSettings::receive_buffer, 512, MAX_BUFFER},
	{"zero_window_probe", &TcpSettings::zero_window_probe, 10, 600000},
	{"time_wait", &TcpSettings::time_wait, 0, 600000},
	{"max_connections", &TcpSettings::max_connections, 1, 65536},	// a connection's number holds the slot in 16 bits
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

TcpSettings read_settings(qos::config::Reader &file)
{
	namespace detail = netstack::tcp::detail;
	const TcpSettings defaults;
	auto settings = defaults;
	std::array<std::uint32_t, detail::SETTING_COUNT> set_on_line{};	// 0: not in the file
	while (file.next_line()) {
		const auto *description = detail::description_of(file.word());
		if (description == nullptr) {
			file.refuse("no such setting");
			continue;
		}
		const auto value = file.number(description->min, description->max);
		if (file.is_line_good()) {
			settings.*description->member = value;
			set_on_line[static_cast<std::uint32_t>(description - detail::DESCRIPTIONS)] = file.line();
		}
	}
	// the defaults agree with each other: undoing what the file set ends every contradiction
	while (const auto *relation = detail::broken_relation(settings)) {
		const auto smaller = detail::index_of(relation->smaller);
		const auto larger = detail::index_of(relation->larger);
		const auto undone = set_on_line[smaller] > set_on_line[larger] ? smaller : larger;
		if (set_on_line[undone] == 0) {
			break;	// not the file's doing (can't happen with consistent defaults)
		}
		const auto &description = detail::DESCRIPTIONS[undone];
		settings.*description.member = defaults.*description.member;
		std::string why{description.name};
		why += ": keeps its default, ";
		why += detail::DESCRIPTIONS[smaller].name;
		why += " can't be more than ";
		why += detail::DESCRIPTIONS[larger].name;
		file.refuse_line(set_on_line[undone], std::move(why));
		set_on_line[undone] = 0;
	}
	return settings;
}

} // namespace netstack::tcp
