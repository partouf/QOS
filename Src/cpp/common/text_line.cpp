// A line of text in a fixed buffer (see qos/text_line.h)
#include "qos/text_line.h"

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

TextLine &TextLine::add_number(std::uint32_t value)
{
	char digits[10];
	std::uint32_t count = 0;
	do {
		digits[count++] = static_cast<char>('0' + value % 10);
		value /= 10;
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
