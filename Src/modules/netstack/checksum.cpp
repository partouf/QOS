// The Internet checksum (see checksum.h)
#include "checksum.h"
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

void Checksum::add(const std::span<const std::byte> bytes)
{
	namespace detail = netstack::checksum::detail;
	std::size_t i = 0;
	for (; i + 1 < bytes.size(); i += 2) {
		sum_ += read16(bytes.data() + i);
		if (sum_ >= detail::FOLD_ABOVE) {
			sum_ = detail::folded(sum_);
		}
	}
	if (i < bytes.size()) {
		sum_ += std::to_integer<std::uint32_t>(bytes[i]) << 8;
	}
}

void Checksum::add16(const std::uint16_t word)
{
	namespace detail = netstack::checksum::detail;
	sum_ += word;
	if (sum_ >= detail::FOLD_ABOVE) {
		sum_ = detail::folded(sum_);
	}
}

void Checksum::add32(const std::uint32_t value)
{
	add16(static_cast<std::uint16_t>(value >> 16));
	add16(static_cast<std::uint16_t>(value));
}

std::uint16_t Checksum::result() const
{
	return static_cast<std::uint16_t>(~netstack::checksum::detail::folded(sum_));
}

} // namespace netstack
