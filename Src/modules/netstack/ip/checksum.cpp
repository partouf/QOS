// The Internet checksum (see checksum.h)
#include "ip/checksum.h"
#include "byte_order.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack::checksum::detail {

// Folding the carries in at the end is exact as long as the sum doesn't
// overflow 32 bits: fold before it could
constexpr std::uint32_t FOLD_ABOVE = 0x80000000;

std::uint32_t folded(std::uint32_t sum)
{
	while ((sum >> 16) != 0) {
		sum = (sum & 0xFFFF) + (sum >> 16);
	}
	return sum;
}

} // namespace netstack::checksum::detail

namespace netstack {

void Checksum::add_word(const std::uint32_t word)
{
	namespace detail = netstack::checksum::detail;
	sum_ += word;
	if (sum_ >= detail::FOLD_ABOVE) {
		sum_ = detail::folded(sum_);
	}
}

void Checksum::add(const std::span<const std::byte> bytes)
{
	std::size_t i = 0;
	if (has_odd_byte_ && !bytes.empty()) {
		add_word(odd_byte_ << 8 | std::to_integer<std::uint32_t>(bytes[0]));
		has_odd_byte_ = false;
		i = 1;
	}
	for (; i + 1 < bytes.size(); i += 2) {
		add_word(read16(bytes.data() + i));
	}
	if (i < bytes.size()) {
		odd_byte_ = std::to_integer<std::uint32_t>(bytes[i]);
		has_odd_byte_ = true;
	}
}

void Checksum::add16(const std::uint16_t word)
{
	if (has_odd_byte_) {
		std::byte bytes[2];
		write16(bytes, word);
		add(bytes);
		return;
	}
	add_word(word);
}

void Checksum::add32(const std::uint32_t value)
{
	add16(static_cast<std::uint16_t>(value >> 16));
	add16(static_cast<std::uint16_t>(value));
}

void Checksum::add(const Checksum &other)
{
	add_word(netstack::checksum::detail::folded(other.sum_));
	odd_byte_ = other.odd_byte_;
	has_odd_byte_ = other.has_odd_byte_;
}

void Checksum::add_copied(const std::span<std::byte> to, const std::span<const std::byte> from)
{
	std::size_t i = 0;
	auto *out = to.data();
	const auto *in = from.data();
	if (has_odd_byte_ && !from.empty()) {
		out[0] = in[0];
		add_word(odd_byte_ << 8 | std::to_integer<std::uint32_t>(in[0]));
		has_odd_byte_ = false;
		i = 1;
	}
	for (; i + 1 < from.size(); i += 2) {
		out[i] = in[i];
		out[i + 1] = in[i + 1];
		add_word(read16(in + i));
	}
	if (i < from.size()) {
		out[i] = in[i];
		odd_byte_ = std::to_integer<std::uint32_t>(in[i]);
		has_odd_byte_ = true;
	}
}

std::uint16_t Checksum::result() const
{
	namespace detail = netstack::checksum::detail;
	auto sum = sum_;
	if (has_odd_byte_) {
		sum = detail::folded(sum) + (odd_byte_ << 8);
	}
	return static_cast<std::uint16_t>(~detail::folded(sum));
}

} // namespace netstack
