/* NetSurf on QOS: grapheme clusters (UAX #29, extended grapheme clusters)
 * for Intl.Segmenter (dukky_intl.cpp). Plain C++ over code points, so the
 * host tests can check it against Unicode's GraphemeBreakTest.txt. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace intl::graphemes {

/* Grapheme_Cluster_Break, as make_unicode_tables.py numbers it */
enum class Break : std::uint8_t {
	OTHER,
	CR,
	LF,
	CONTROL,
	EXTEND,
	ZWJ,
	REGIONAL_INDICATOR,
	PREPEND,
	SPACING_MARK,
	L,
	V,
	T,
	LV,
	LVT,
};

/* Indic_Conjunct_Break */
enum class IndicConjunct : std::uint8_t {
	NONE,
	LINKER,
	CONSONANT,
	EXTEND,
};

/* A code point's properties (dukky_intl_unicode.cpp): its Break in the
 * low four bits, Extended_Pictographic, its IndicConjunct */
constexpr std::uint8_t BREAK_MASK = 0x0F;
constexpr std::uint8_t EXTENDED_PICTOGRAPHIC = 0x10;
constexpr unsigned INDIC_CONJUNCT_SHIFT = 5;

std::uint8_t properties_of(char32_t code_point);

/* Where the grapheme clusters of code_points start: indices into it, in
 * order, the first 0 (none if it is empty) */
std::vector<std::size_t> cluster_starts(std::span<const char32_t> code_points);

} // namespace intl::graphemes
