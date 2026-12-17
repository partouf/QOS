// GUIDs as text (see qos/guid.h)
#include "qos/guid.h"

#include <cstdint>

namespace qos {

void format_guid(const std::uint8_t (&guid)[16], char (&text)[36])
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	constexpr std::uint8_t ORDER[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::uint32_t at = 0;
	for (std::uint32_t i = 0; i < 16; ++i) {
		if (i == 4 || i == 6 || i == 8 || i == 10) {
			text[at++] = '-';
		}
		const auto byte = guid[ORDER[i]];
		text[at++] = DIGITS[byte >> 4];
		text[at++] = DIGITS[byte & 0xF];
	}
}

} // namespace qos
