// TCP segments (see tcp_segment.h)
#include "tcp/tcp_segment.h"
#include "byte_order.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack::tcp::detail {

// Header offsets
constexpr std::uint32_t SOURCE_PORT = 0;
constexpr std::uint32_t DESTINATION_PORT = 2;
constexpr std::uint32_t SEQUENCE = 4;
constexpr std::uint32_t ACKNOWLEDGEMENT = 8;
constexpr std::uint32_t DATA_OFFSET = 12;	// the header's length in words (high 4 bits)
constexpr std::uint32_t FLAGS = 13;
constexpr std::uint32_t WINDOW = 14;
constexpr std::uint32_t CHECKSUM = 16;
constexpr std::uint32_t URGENT_POINTER = 18;

// Options (RFC 9293 §3.2)
constexpr std::uint8_t END_OF_OPTIONS = 0;
constexpr std::uint8_t NO_OPERATION = 1;
constexpr std::uint8_t MAXIMUM_SEGMENT_SIZE = 2;
constexpr std::uint8_t MSS_LENGTH = 4;
constexpr std::uint8_t WINDOW_SCALE = 3;
constexpr std::uint8_t WINDOW_SCALE_LENGTH = 3;
constexpr std::uint32_t MIN_OPTION_LENGTH = 2;	// kind and length

constexpr std::uint32_t MIN_WORDS = HEADER_SIZE / 4;
constexpr std::uint32_t MAX_SEGMENT = ipv4::MAX_PACKET - ipv4::HEADER_SIZE;

struct Options {
	std::optional<std::uint16_t> mss;
	std::optional<std::uint8_t> window_scale;
};

// The options this reads; refused if one is malformed
std::expected<Options, Refusal> options_of(const std::span<const std::byte> options)
{
	Options found;
	std::size_t i = 0;
	while (i < options.size()) {
		const auto kind = std::to_integer<std::uint8_t>(options[i]);
		if (kind == END_OF_OPTIONS) {
			break;
		}
		if (kind == NO_OPERATION) {
			++i;
			continue;
		}
		if (i + 1 >= options.size()) {
			return std::unexpected(Refusal::BAD_OPTION);
		}
		const std::uint32_t length = std::to_integer<std::uint8_t>(options[i + 1]);
		if (length < MIN_OPTION_LENGTH || i + length > options.size()) {
			return std::unexpected(Refusal::BAD_OPTION);
		}
		if (kind == MAXIMUM_SEGMENT_SIZE) {
			if (length != MSS_LENGTH) {
				return std::unexpected(Refusal::BAD_OPTION);
			}
			found.mss = read16(options.data() + i + 2);
		} else if (kind == WINDOW_SCALE) {
			if (length != WINDOW_SCALE_LENGTH) {
				return std::unexpected(Refusal::BAD_OPTION);
			}
			const auto shift = std::to_integer<std::uint8_t>(options[i + 2]);
			found.window_scale = shift < MAX_WINDOW_SCALE ? shift : MAX_WINDOW_SCALE;
		}
		i += length;
	}
	return found;
}

} // namespace netstack::tcp::detail

namespace netstack::tcp {

std::uint32_t Segment::length() const
{
	return static_cast<std::uint32_t>(payload.size()) + (header.flags.has(Flag::SYN) ? 1 : 0)
		+ (header.flags.has(Flag::FIN) ? 1 : 0);
}

std::expected<Segment, Refusal> read(const ipv4::Packet &packet)
{
	namespace detail = netstack::tcp::detail;
	if (packet.protocol != ipv4::Protocol::TCP) {
		return std::unexpected(Refusal::NOT_TCP);
	}
	const auto bytes = packet.payload;
	if (bytes.size() < HEADER_SIZE) {
		return std::unexpected(Refusal::TOO_SHORT);
	}
	const auto *header = bytes.data();
	const std::uint32_t size = (std::to_integer<std::uint32_t>(header[detail::DATA_OFFSET]) >> 4) * 4;
	if (size < detail::MIN_WORDS * 4 || size > bytes.size()) {
		return std::unexpected(Refusal::BAD_HEADER_LENGTH);
	}
	auto sum = ipv4::pseudo_header_sum(packet.source, packet.destination, ipv4::Protocol::TCP,
		static_cast<std::uint16_t>(bytes.size()));
	sum.add(bytes);
	if (sum.result() != 0) {
		return std::unexpected(Refusal::BAD_CHECKSUM);
	}
	const auto options = detail::options_of(bytes.subspan(HEADER_SIZE, size - HEADER_SIZE));
	if (!options) {
		return std::unexpected(options.error());
	}
	return Segment{
		.source = {packet.source, Port{read16(header + detail::SOURCE_PORT)}},
		.destination = {packet.destination, Port{read16(header + detail::DESTINATION_PORT)}},
		.header = {
			.source_port = Port{read16(header + detail::SOURCE_PORT)},
			.destination_port = Port{read16(header + detail::DESTINATION_PORT)},
			.sequence = SequenceNumber{read32(header + detail::SEQUENCE)},
			.acknowledgement = SequenceNumber{read32(header + detail::ACKNOWLEDGEMENT)},
			.flags = Flags::from_bits(std::to_integer<std::uint8_t>(header[detail::FLAGS])),
			.window = read16(header + detail::WINDOW),
			.urgent_pointer = read16(header + detail::URGENT_POINTER),
			.mss = options->mss,
			.window_scale = options->window_scale,
		},
		.payload = bytes.subspan(size),
	};
}

std::uint32_t header_size(const Header &header)
{
	return HEADER_SIZE + (header.mss ? MSS_OPTION_SIZE : 0) + (header.window_scale ? WINDOW_SCALE_OPTION_SIZE : 0);
}

bool write_header(const std::span<std::byte> segment, const Header &header, const ipv4::Address source,
	const ipv4::Address destination, const std::optional<Checksum> &payload_sum)
{
	namespace detail = netstack::tcp::detail;
	const auto size = header_size(header);
	if (segment.size() < size || segment.size() > detail::MAX_SEGMENT) {
		return false;
	}
	auto *bytes = segment.data();
	write16(bytes + detail::SOURCE_PORT, header.source_port.value);
	write16(bytes + detail::DESTINATION_PORT, header.destination_port.value);
	write32(bytes + detail::SEQUENCE, header.sequence.value());
	write32(bytes + detail::ACKNOWLEDGEMENT, header.flags.has(Flag::ACK) ? header.acknowledgement.value() : 0);
	bytes[detail::DATA_OFFSET] = static_cast<std::byte>(size / 4 << 4);
	bytes[detail::FLAGS] = static_cast<std::byte>(header.flags.bits());
	write16(bytes + detail::WINDOW, header.window);
	write16(bytes + detail::CHECKSUM, 0);
	write16(bytes + detail::URGENT_POINTER, header.urgent_pointer);
	auto *option = bytes + HEADER_SIZE;
	if (header.mss) {
		option[0] = std::byte{detail::MAXIMUM_SEGMENT_SIZE};
		option[1] = std::byte{detail::MSS_LENGTH};
		write16(option + 2, *header.mss);
		option += MSS_OPTION_SIZE;
	}
	if (header.window_scale) {
		option[0] = std::byte{detail::NO_OPERATION};	// the header stays a multiple of 4
		option[1] = std::byte{detail::WINDOW_SCALE};
		option[2] = std::byte{detail::WINDOW_SCALE_LENGTH};
		option[3] = std::byte{*header.window_scale};
	}
	auto sum = ipv4::pseudo_header_sum(source, destination, ipv4::Protocol::TCP, static_cast<std::uint16_t>(segment.size()));
	sum.add(segment.first(size));
	if (payload_sum) {
		sum.add(*payload_sum);
	} else {
		sum.add(segment.subspan(size));
	}
	write16(bytes + detail::CHECKSUM, sum.result());
	return true;
}

} // namespace netstack::tcp
