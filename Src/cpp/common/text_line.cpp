// A line of text in a fixed buffer (see qos/text_line.h)
#include "qos/text_line.h"

namespace qos::text_line::detail {

// value / 10, its remainder into remainder: in 16-bit steps, so only 32-bit
// divisions (32-bit code without libgcc has no 64-bit one)
std::uint64_t divide_by_10(const std::uint64_t value, std::uint32_t &remainder)
{
	std::uint64_t quotient = 0;
	remainder = 0;
	for (int shift = 48; shift >= 0; shift -= 16) {
		const auto part = remainder << 16 | static_cast<std::uint32_t>(value >> shift & 0xFFFF);
		quotient |= static_cast<std::uint64_t>(part / 10) << shift;
		remainder = part % 10;
	}
	return quotient;
}

} // namespace qos::text_line::detail

namespace qos {

TextLine &TextLine::add(const std::string_view text)
{
	for (const char c : text) {
		if (length_ == CAPACITY) {
			break;
		}
		characters_[length_++] = c;
	}
	return *this;
}

TextLine &TextLine::add_number(std::uint64_t value)
{
	char digits[20];
	std::uint32_t count = 0;
	do {
		std::uint32_t digit = 0;
		value = text_line::detail::divide_by_10(value, digit);
		digits[count++] = static_cast<char>('0' + digit);
	} while (value != 0);
	while (count != 0) {
		add(std::string_view{&digits[--count], 1});
	}
	return *this;
}

TextLine &TextLine::add_hex(const std::uint32_t value)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	add("0x");
	for (int shift = 28; shift >= 0; shift -= 4) {
		add(std::string_view{&DIGITS[(value >> shift) & 0xF], 1});
	}
	return *this;
}

std::string_view TextLine::view() const
{
	return std::string_view{characters_, length_};
}

} // namespace qos
