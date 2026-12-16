#pragma once

// Every number TCP tunes, with its default, and the reader of the file that
// changes them, etc/tcp.conf (from Src/tcp.conf): one setting per line,
//
//   # name value: times in milliseconds, sizes in bytes
//   time_wait 60000
//
// words separated by spaces or tabs, '#' starting a comment. A line with an
// unknown name, a value that isn't a number or is outside the setting's
// range, or a value that contradicts another setting (min_rto <=
// initial_rto <= max_rto, ...) is a problem of that line: the setting keeps
// its default. When two settings contradict each other, the one set later
// in the file goes back to its default. The file only reads the text;
// applying it is the module's.
//
//   const auto read = netstack::tcp::read_settings(text);
//   for (const auto &problem : read.problems) { ... problem.line, problem.error ... }
//   use(read.settings);

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace netstack::tcp {

struct TcpSettings {
	std::uint32_t connect_timeout = 75000;		// SYN-SENT: give up connecting
	std::uint32_t syn_retries = 5;			// SYN or SYN-ACK sent at most this many times again
	std::uint32_t handshake_timeout = 75000;	// SYN-RECEIVED: a half-open connection is dropped silently
	std::uint32_t initial_rto = 1000;		// RFC 6298, until the first round-trip sample
	std::uint32_t min_rto = 200;
	std::uint32_t max_rto = 60000;
	std::uint32_t syn_retry_rto = 3000;		// RTO once established if the SYN was retransmitted (RFC 6298 §5.7)
	std::uint32_t retransmit_timeout = 100000;	// R2: give up on unacknowledged data
	std::uint32_t retransmit_warn = 3;		// R1: retransmissions before the next hop's MAC is asked for again
	std::uint32_t initial_window = 4;		// segments (RFC 5681's IW)
	std::uint32_t mss = 1460;			// what this side announces
	std::uint32_t default_peer_mss = 536;		// when the peer's SYN names none (RFC 9293 §3.7.1)
	std::uint32_t ack_every = 2;			// segments with data before an in-order ACK goes out at once
	std::uint32_t duplicate_acks = 3;		// fast retransmit after this many (RFC 5681)
	std::uint32_t send_buffer = 16384;		// per connection
	std::uint32_t receive_buffer = 1048576;		// per connection; above 65535 with window scaling, if the peer does it too
	std::uint32_t zero_window_probe = 200;		// first probe of a zero window, then doubling up to max_rto
	std::uint32_t time_wait = 60000;		// 2MSL (also how long FIN-WAIT-2 waits for the peer's FIN)
	std::uint32_t max_connections = 32;		// slots, made when netstack starts
	std::uint32_t default_backlog = 8;		// finished handshakes a listener keeps until accepted

	friend constexpr bool operator==(const TcpSettings &, const TcpSettings &) = default;
};

// One setting: its name in the file, where it is, its range
struct SettingDescription {
	std::string_view name;
	std::uint32_t TcpSettings::*member;
	std::uint32_t min;
	std::uint32_t max;
};

// Every setting, in the order TcpSettings has them
[[nodiscard]] std::span<const SettingDescription> setting_descriptions();

enum class SettingError : std::uint8_t {
	UNKNOWN_NAME,
	MISSING_VALUE,
	NOT_A_NUMBER,
	OUT_OF_RANGE,		// outside the setting's own range
	CONTRADICTS,		// against another setting (it keeps its default)
	UNEXPECTED_WORD,	// more after the value
};

struct SettingProblem {
	std::uint32_t line = 0;		// from 1
	SettingError error{};
	std::string_view name;		// as the line has it (points into the text)
};

struct SettingsRead {
	TcpSettings settings;
	std::vector<SettingProblem> problems;	// in the order of the lines
};

[[nodiscard]] SettingsRead read_settings(std::string_view text);

// Whether the settings agree with every range and each other (the
// defaults do; so does what read_settings gives)
[[nodiscard]] bool is_consistent(const TcpSettings &settings);

} // namespace netstack::tcp
