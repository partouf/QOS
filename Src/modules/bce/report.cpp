// The driver's lines on the screen (report.h)
#include "report.h"

#include "qos/modules/debug.h"

namespace bce::report {

qos::TextLine line(const std::uint32_t card)
{
	qos::TextLine begun;
	begun.add("bce ").add_number(card).add(": ");
	return begun;
}

void say(const qos::TextLine &line)
{
	auto whole = line;
	debug::print(whole.add("\n").view());	// in one piece: not mixed with other processors' output
}

void say(const std::uint32_t card, const std::string_view text)
{
	auto begun = line(card);
	say(begun.add(text));
}

qos::TextLine &add_byte(qos::TextLine &line, const std::uint8_t value)
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	const char digits[] = {DIGITS[value >> 4], DIGITS[value & 0xF]};
	return line.add(std::string_view{digits, 2});
}

} // namespace bce::report
