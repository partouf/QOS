// SNTP (RFC 5905, section 14): one client request, the server's answer
// read back, and what the two say about this clock. Times are nanoseconds
// since 1970 (UTC), as clock_gettime gives them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ntpdate::sntp {

constexpr std::size_t PACKET_SIZE = 48;
using Packet = std::array<std::byte, PACKET_SIZE>;

// A request sent at sent_at: version 4, client mode, sent_at as its
// transmit timestamp (which the server echoes back)
Packet request_at(std::int64_t sent_at);

struct Sample {
	std::int64_t offset;	// what to add to this clock
	std::int64_t delay;	// the round trip, without the server's time
	std::uint8_t stratum;
};

// The answer to request_at(sent_at), received at received_at; none if it
// isn't one: too short, not a server's, a kiss-o'-death (stratum 0) or
// unsynchronised server, or not echoing sent_at
std::optional<Sample> sample_of(std::span<const std::byte> answer, std::int64_t sent_at, std::int64_t received_at);

} // namespace ntpdate::sntp
