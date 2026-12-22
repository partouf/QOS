/* NetSurf on QOS: Intl.NumberFormat's formatting (dukky_intl.cpp), for
 * en-US: digits 0-9, "," between groups of three, "." before the
 * fraction, "-" and "+" as signs; rounding half away from zero */
#pragma once

#include <cstdint>
#include <string>

namespace intl::numbers {

enum class Style : std::uint8_t {
	DECIMAL,
	PERCENT,	/* times 100, with "%" */
};

enum class Grouping : std::uint8_t {
	NONE,		/* false */
	ALWAYS,		/* "always", and "auto" for en */
	MIN2,		/* only from five integer digits on */
};

enum class SignDisplay : std::uint8_t {
	AUTO,		/* "-" for negative numbers, -0 included */
	NEVER,
	ALWAYS,		/* "+" for the others */
	EXCEPT_ZERO,	/* no sign for a number that rounds to 0 */
	NEGATIVE,	/* "-" only for one that doesn't round to 0 */
};

struct Options {
	Style style = Style::DECIMAL;
	Grouping grouping = Grouping::ALWAYS;
	SignDisplay sign_display = SignDisplay::AUTO;
	int minimum_integer_digits = 1;
	int minimum_fraction_digits = 0;
	int maximum_fraction_digits = 3;
	int minimum_significant_digits = 0;	/* 0: by fraction digits */
	int maximum_significant_digits = 0;
};

std::string format(double number, const Options &options);

} // namespace intl::numbers
