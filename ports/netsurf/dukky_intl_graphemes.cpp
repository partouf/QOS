/* NetSurf on QOS: grapheme cluster boundaries (dukky_intl_graphemes.h), by
 * UAX #29's rules GB3 to GB999 (Unicode 15.1, GB9c included) */
#include "dukky_intl_graphemes.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace intl::graphemes::detail {

struct Properties {
	Break kind;
	bool is_extended_pictographic;
	IndicConjunct indic_conjunct;
};

static Properties properties(const char32_t code_point)
{
	const std::uint8_t bits = properties_of(code_point);
	return {.kind = static_cast<Break>(bits & BREAK_MASK),
		.is_extended_pictographic = (bits & EXTENDED_PICTOGRAPHIC) != 0,
		.indic_conjunct = static_cast<IndicConjunct>(bits >> INDIC_CONJUNCT_SHIFT & 3)};
}

static bool is_control(const Break kind)
{
	return kind == Break::CONTROL || kind == Break::CR || kind == Break::LF;
}

/* GB9c's sequence so far: a consonant, then extends and linkers */
enum class Conjunct : std::uint8_t {
	NONE,
	AFTER_CONSONANT,	/* no linker yet */
	AFTER_LINKER,
};

/* What the rules need to know of the code points before the next one */
struct State {
	Conjunct conjunct = Conjunct::NONE;
	bool is_in_pictographic = false;	/* ExtPict Extend* */
	bool is_after_pictographic_zwj = false;	/* ExtPict Extend* ZWJ */
	std::size_t regional_indicators = 0;	/* how many in a row */
};

static State after(const State &state, const Properties &code)
{
	State next;
	next.is_after_pictographic_zwj = state.is_in_pictographic && code.kind == Break::ZWJ;
	next.is_in_pictographic = code.is_extended_pictographic ||
		(state.is_in_pictographic && code.kind == Break::EXTEND);
	next.regional_indicators = code.kind == Break::REGIONAL_INDICATOR ? state.regional_indicators + 1 : 0;
	if (code.indic_conjunct == IndicConjunct::CONSONANT) {
		next.conjunct = Conjunct::AFTER_CONSONANT;
	} else if (code.indic_conjunct == IndicConjunct::LINKER && state.conjunct != Conjunct::NONE) {
		next.conjunct = Conjunct::AFTER_LINKER;
	} else if (code.indic_conjunct == IndicConjunct::EXTEND && state.conjunct != Conjunct::NONE) {
		next.conjunct = state.conjunct;
	}
	return next;
}

/* Whether a cluster ends between before and code (the state: of what came
 * up to and including before) */
static bool is_boundary(const State &state, const Properties &before, const Properties &code)
{
	const Break left = before.kind;
	const Break right = code.kind;
	if (left == Break::CR && right == Break::LF) {
		return false;	/* GB3 */
	}
	if (is_control(left) || is_control(right)) {
		return true;	/* GB4, GB5 */
	}
	if (left == Break::L && (right == Break::L || right == Break::V || right == Break::LV || right == Break::LVT)) {
		return false;	/* GB6 */
	}
	if ((left == Break::LV || left == Break::V) && (right == Break::V || right == Break::T)) {
		return false;	/* GB7 */
	}
	if ((left == Break::LVT || left == Break::T) && right == Break::T) {
		return false;	/* GB8 */
	}
	if (right == Break::EXTEND || right == Break::ZWJ || right == Break::SPACING_MARK || left == Break::PREPEND) {
		return false;	/* GB9, GB9a, GB9b */
	}
	if (state.conjunct == Conjunct::AFTER_LINKER && code.indic_conjunct == IndicConjunct::CONSONANT) {
		return false;	/* GB9c */
	}
	if (state.is_after_pictographic_zwj && code.is_extended_pictographic) {
		return false;	/* GB11 */
	}
	if (left == Break::REGIONAL_INDICATOR && right == Break::REGIONAL_INDICATOR &&
		state.regional_indicators % 2 == 1) {
		return false;	/* GB12, GB13 */
	}
	return true;		/* GB999 */
}

} // namespace intl::graphemes::detail

std::vector<std::size_t> intl::graphemes::cluster_starts(const std::span<const char32_t> code_points)
{
	std::vector<std::size_t> starts;
	if (code_points.empty()) {
		return starts;
	}
	starts.push_back(0);
	detail::Properties before = detail::properties(code_points[0]);
	detail::State state = detail::after({}, before);
	for (std::size_t i = 1; i < code_points.size(); i++) {
		const detail::Properties code = detail::properties(code_points[i]);
		if (detail::is_boundary(state, before, code)) {
			starts.push_back(i);
		}
		state = detail::after(state, code);
		before = code;
	}
	return starts;
}
