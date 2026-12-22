/* NetSurf on QOS: Intl.Collator's comparison (dukky_intl.cpp), for en: a
 * simplified Unicode collation (UTS #10). Code points are ordered by
 * group (spaces, punctuation, symbols, digits, letters), letters by their
 * base letter, then by accent, then by case; numeric compares runs of
 * digits by value. No contractions or expansions, no compatibility
 * decompositions, no per-script orders beyond code point order. */
#pragma once

#include <cstdint>
#include <span>

namespace intl::collation {

enum class Sensitivity : std::uint8_t {
	BASE,		/* base letters only */
	ACCENT,		/* and accents */
	CASE,		/* base letters and case */
	VARIANT,	/* everything */
};

enum class CaseFirst : std::uint8_t {
	NONE,		/* "false": lower case first, as en has it */
	UPPER,
	LOWER,
};

struct Options {
	Sensitivity sensitivity = Sensitivity::VARIANT;
	CaseFirst case_first = CaseFirst::NONE;
	bool is_numeric = false;
	bool ignores_punctuation = false;
};

/* Negative if a sorts before b, positive if after, 0 if they are equal
 * at the options' sensitivity */
int compare(std::span<const char32_t> a, std::span<const char32_t> b, const Options &options);

} // namespace intl::collation
