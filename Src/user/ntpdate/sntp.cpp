#include "sntp.h"

namespace ntpdate::sntp::detail {

constexpr std::int64_t NANOSECONDS_PER_SECOND = 1'000'000'000;
// 1900 (NTP's era 0) to 1970
constexpr std::int64_t SECONDS_1900_TO_1970 = 2'208'988'800;
constexpr std::uint8_t VERSION = 4;
constexpr std::uint8_t MODE_CLIENT = 3;
constexpr std::uint8_t MODE_SERVER = 4;
constexpr std::uint8_t LEAP_UNSYNCHRONISED = 3;
constexpr std::uint8_t MAX_STRATUM = 15;
// Offsets of the fields in a packet
constexpr std::size_t FIRST = 0;	// leap (2 bits), version (3), mode (3)
constexpr std::size_t STRATUM = 1;
constexpr std::size_t ORIGIN = 24;	// the client's transmit timestamp, echoed
constexpr std::size_t RECEIVE = 32;
constexpr std::size_t TRANSMIT = 40;

// An NTP timestamp: seconds since 1900 (32 bits), the fraction (32 bits)
std::uint64_t timestamp_of(const std::int64_t time)
{
	const auto seconds = time / NANOSECONDS_PER_SECOND;
	const auto nanoseconds = static_cast<std::uint64_t>(time % NANOSECONDS_PER_SECOND);
	const auto fraction = (nanoseconds << 32) / NANOSECONDS_PER_SECOND;
	return (static_cast<std::uint64_t>(seconds + SECONDS_1900_TO_1970) << 32) | fraction;
}

// Era 0 ends in 2036: seconds with the top bit clear are of era 1 (RFC 4330, 3)
std::int64_t time_of(const std::uint64_t timestamp)
{
	const auto ntp_seconds = static_cast<std::uint32_t>(timestamp >> 32);
	const auto fraction = static_cast<std::uint32_t>(timestamp);
	const std::int64_t era_start = (ntp_seconds & 0x8000'0000U) != 0 ? 0 : std::int64_t{1} << 32;
	const auto seconds = era_start + ntp_seconds - SECONDS_1900_TO_1970;
	const auto nanoseconds = static_cast<std::int64_t>((std::uint64_t{fraction} * NANOSECONDS_PER_SECOND) >> 32);
	return seconds * NANOSECONDS_PER_SECOND + nanoseconds;
}

void put(Packet &packet, const std::size_t at, const std::uint64_t timestamp)
{
	for (std::size_t i = 0; i < 8; ++i) {
		packet[at + i] = static_cast<std::byte>(timestamp >> (56 - 8 * i));
	}
}

std::uint64_t get(const std::span<const std::byte> packet, const std::size_t at)
{
	std::uint64_t timestamp = 0;
	for (std::size_t i = 0; i < 8; ++i) {
		timestamp = (timestamp << 8) | std::to_integer<std::uint64_t>(packet[at + i]);
	}
	return timestamp;
}

} // namespace ntpdate::sntp::detail

namespace ntpdate::sntp {

Packet request_at(const std::int64_t sent_at)
{
	Packet packet{};
	packet[detail::FIRST] = static_cast<std::byte>((detail::VERSION << 3) | detail::MODE_CLIENT);
	detail::put(packet, detail::TRANSMIT, detail::timestamp_of(sent_at));
	return packet;
}

std::optional<Sample> sample_of(const std::span<const std::byte> answer, const std::int64_t sent_at,
	const std::int64_t received_at)
{
	if (answer.size() < PACKET_SIZE) {
		return std::nullopt;
	}
	const auto first = std::to_integer<std::uint8_t>(answer[detail::FIRST]);
	const auto stratum = std::to_integer<std::uint8_t>(answer[detail::STRATUM]);
	const auto transmit = detail::get(answer, detail::TRANSMIT);
	if ((first & 7) != detail::MODE_SERVER || (first >> 6) == detail::LEAP_UNSYNCHRONISED || stratum == 0
		|| stratum > detail::MAX_STRATUM || transmit == 0
		|| detail::get(answer, detail::ORIGIN) != detail::timestamp_of(sent_at)) {
		return std::nullopt;
	}
	// T1 sent_at, T2 the server received it, T3 it answered, T4 received_at
	const auto received_by_server = detail::time_of(detail::get(answer, detail::RECEIVE));
	const auto answered = detail::time_of(transmit);
	return Sample{
		.offset = ((received_by_server - sent_at) + (answered - received_at)) / 2,
		.delay = (received_at - sent_at) - (answered - received_by_server),
		.stratum = stratum,
	};
}

} // namespace ntpdate::sntp
