/* NetSurf on QOS: the Unicode properties Intl.Collator compares by
 * (dukky_intl_collation.cpp); the tables are in dukky_intl_unicode.cpp,
 * written by make_unicode_tables.py from UnicodeData.txt */
#pragma once

#include <cstdint>

namespace intl::unicode {

/* What a code point is to a comparison, in the order of the root
 * collation's groups (UTS #10: spaces, punctuation, symbols, digits,
 * letters) */
enum class Group : std::uint8_t {
	IGNORABLE,	/* controls and format characters (Cc, Cf) */
	ACCENT,		/* a combining mark (Mn, Me): weighs as an accent only */
	SPACE,		/* Zs, Zl, Zp */
	PUNCTUATION,	/* P* */
	SYMBOL,		/* S* */
	DIGIT,		/* Nd */
	LETTER,		/* letters and everything else */
};

Group group_of(char32_t code_point);

/* A letter as comparisons see it: its base (the first code point of its
 * canonical decomposition, lower case), the first accent of that
 * decomposition (0: none) and whether it is upper or title case */
struct Letter {
	char32_t base;
	char32_t accent;
	bool is_upper;
};

Letter letter_of(char32_t code_point);

/* A decimal digit's value (Nd), -1 for any other code point */
int digit_value(char32_t code_point);

} // namespace intl::unicode
