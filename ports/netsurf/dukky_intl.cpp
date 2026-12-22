/* NetSurf on QOS: Intl (ECMA-402), for the locale en-US only and the time
 * zone UTC: Intl.Collator (dukky_intl_collation.h), Intl.NumberFormat
 * (dukky_intl_numbers.h), Intl.DateTimeFormat (dukky_intl_dates.h) and
 * Intl.Segmenter by grapheme clusters (dukky_intl_graphemes.h). Any
 * requested locale resolves to en-US; options en-US can't honour (other
 * time zones, currencies, units, other notations, word and sentence
 * segments) are a RangeError, members not here are left off (formatToParts,
 * Intl.Locale, ...). Each object keeps its options in an ArrayBuffer under
 * a hidden property. Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <vector>

#include "dukky_intl_collation.h"
#include "dukky_intl_dates.h"
#include "dukky_intl_graphemes.h"
#include "dukky_intl_numbers.h"

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "javascript/duktape/dukky.h"
}

/* On an object: its options (an ArrayBuffer); on a Segments object its
 * input, its UTF-8 bytes and its clusters; on a segment iterator its
 * Segments object and the next cluster; a bound compare or format */
#define OPTIONS_MAGIC MAGIC(INTL_OPTIONS)
#define INPUT_MAGIC MAGIC(INTL_SEGMENTS_INPUT)
#define BYTES_MAGIC MAGIC(INTL_SEGMENTS_BYTES)
#define CLUSTERS_MAGIC MAGIC(INTL_SEGMENTS_CLUSTERS)
#define SEGMENTS_MAGIC MAGIC(INTL_ITERATOR_SEGMENTS)
#define NEXT_MAGIC MAGIC(INTL_ITERATOR_NEXT)
#define BOUND_MAGIC MAGIC(INTL_BOUND)
/* On the global object: the prototypes */
#define COLLATOR_PROTOTYPE_MAGIC MAGIC(INTL_COLLATOR_PROTOTYPE)
#define NUMBER_FORMAT_PROTOTYPE_MAGIC MAGIC(INTL_NUMBER_FORMAT_PROTOTYPE)
#define DATE_TIME_FORMAT_PROTOTYPE_MAGIC MAGIC(INTL_DATE_TIME_FORMAT_PROTOTYPE)
#define SEGMENTER_PROTOTYPE_MAGIC MAGIC(INTL_SEGMENTER_PROTOTYPE)
#define SEGMENTS_PROTOTYPE_MAGIC MAGIC(INTL_SEGMENTS_PROTOTYPE)
#define ITERATOR_PROTOTYPE_MAGIC MAGIC(INTL_SEGMENT_ITERATOR_PROTOTYPE)

namespace intl_object {

constexpr const char *LOCALE = "en-US";

/* -- Locales ------------------------------------------------------------- */

/* Whether text is a BCP 47 language tag, as far as its shape goes */
static bool is_language_tag(const char *text, size_t length)
{
	size_t start = 0;
	bool is_first = true;
	while (start <= length) {
		size_t end = start;
		bool is_alpha = true;
		while (end < length && text[end] != '-') {
			const char c = text[end];
			const bool is_letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
			if (!is_letter && !(c >= '0' && c <= '9')) {
				return false;
			}
			is_alpha = is_alpha && is_letter;
			end++;
		}
		const size_t size = end - start;
		if (size < 1 || size > 8 || (is_first && (!is_alpha || size < 2 || size == 4))) {
			return false;
		}
		is_first = false;
		start = end + 1;
	}
	return true;
}

/* The locales argument at idx: undefined, a tag or a list of tags; a
 * RangeError for a malformed tag. Calls fn(tag, length) for each. */
template <typename Each>
static void for_each_locale(duk_context *ctx, duk_idx_t idx, const Each &fn)
{
	idx = duk_normalize_index(ctx, idx);
	if (duk_is_undefined(ctx, idx)) {
		return;
	}
	const auto check = [ctx, &fn](duk_idx_t at) {
		if (!duk_is_string(ctx, at) && !duk_is_object(ctx, at)) {
			duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl: a locale must be a string");
		}
		duk_size_t length = 0;
		const char *tag = duk_to_lstring(ctx, at, &length);
		if (!is_language_tag(tag, length)) {
			duk_error(ctx, DUK_ERR_RANGE_ERROR, "Incorrect locale information provided");
		}
		fn(tag, length);
	};
	if (duk_is_string(ctx, idx)) {
		duk_dup(ctx, idx);
		check(-1);
		duk_pop(ctx);
		return;
	}
	if (!duk_is_object(ctx, idx)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl: locales must be a string or a list of them");
	}
	const duk_size_t count = duk_get_length(ctx, idx);
	for (duk_size_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, idx, static_cast<duk_uarridx_t>(i));
		check(-1);
		duk_pop(ctx);
	}
}

/* supportedLocalesOf(locales): those of them en-US serves (language en) */
static duk_ret_t supported_locales_of(duk_context *ctx)
{
	duk_push_array(ctx);
	duk_idx_t array = duk_get_top(ctx) - 1;
	duk_uarridx_t count = 0;
	for_each_locale(ctx, 0, [ctx, array, &count](const char *tag, size_t length) {
		if ((length == 2 || (length > 2 && tag[2] == '-')) && (tag[0] == 'e' || tag[0] == 'E') &&
			(tag[1] == 'n' || tag[1] == 'N')) {
			duk_push_lstring(ctx, tag, length);
			duk_put_prop_index(ctx, array, count++);
		}
	});
	return 1;
}

/* -- Options --------------------------------------------------------------- */

/* The options argument at idx as an object (undefined: an empty one) */
static duk_idx_t options_object(duk_context *ctx, duk_idx_t idx)
{
	idx = duk_normalize_index(ctx, idx);
	if (duk_is_undefined(ctx, idx)) {
		duk_push_object(ctx);
		duk_replace(ctx, idx);
	} else if (!duk_is_object(ctx, idx)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl: options must be an object");
	}
	return idx;
}

/* A string option: the index of its value among allowed, fallback if
 * absent; a RangeError for another value */
static int string_option(duk_context *ctx, duk_idx_t options, const char *name,
	std::initializer_list<const char *> allowed, int fallback)
{
	duk_get_prop_string(ctx, options, name);
	if (duk_is_undefined(ctx, -1)) {
		duk_pop(ctx);
		return fallback;
	}
	const char *value = duk_to_string(ctx, -1);
	int index = 0;
	for (const char *each : allowed) {
		if (strcmp(each, value) == 0) {
			duk_pop(ctx);
			return index;
		}
		index++;
	}
	return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl: %s isn't a valid %s", value, name);
}

/* A boolean option: 0, 1, or -1 if absent */
static int boolean_option(duk_context *ctx, duk_idx_t options, const char *name)
{
	duk_get_prop_string(ctx, options, name);
	const int value = duk_is_undefined(ctx, -1) ? -1 : duk_to_boolean(ctx, -1) ? 1 : 0;
	duk_pop(ctx);
	return value;
}

/* A number option in minimum..maximum, fallback if absent */
static int number_option(duk_context *ctx, duk_idx_t options, const char *name, int minimum, int maximum, int fallback)
{
	duk_get_prop_string(ctx, options, name);
	if (duk_is_undefined(ctx, -1)) {
		duk_pop(ctx);
		return fallback;
	}
	const double value = duk_to_number(ctx, -1);
	duk_pop(ctx);
	if (std::isnan(value) || value < minimum || value > maximum) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl: %s must be from %d to %d", name, minimum, maximum);
	}
	return static_cast<int>(std::floor(value));
}

/* An option en-US can't honour: a RangeError if it is given (and isn't
 * the value en-US has) */
static void unsupported_option(duk_context *ctx, duk_idx_t options, const char *name, const char *own_value)
{
	duk_get_prop_string(ctx, options, name);
	if (!duk_is_undefined(ctx, -1)) {
		const char *value = duk_to_string(ctx, -1);
		if (own_value == nullptr || strcmp(value, own_value) != 0) {
			duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl: %s %s isn't supported here", name, value);
		}
	}
	duk_pop(ctx);
}

/* -- Objects ----------------------------------------------------------------- */

/* Pushes a new object with the prototype under prototype_magic and
 * options (a copy) */
template <typename Options>
static void push_with_options(duk_context *ctx, const char *prototype_magic, const Options &options)
{
	duk_push_object(ctx);
	duk_get_global_string(ctx, prototype_magic);
	duk_set_prototype(ctx, -2);
	void *stored = duk_push_buffer(ctx, sizeof options, false);
	memcpy(stored, &options, sizeof options);
	duk_put_prop_string(ctx, -2, OPTIONS_MAGIC);
}

/* The options of this (a copy); a TypeError if this isn't one of what has
 * them under prototype_magic */
template <typename Options>
static Options this_options(duk_context *ctx, const char *prototype_magic, const char *what)
{
	duk_push_this(ctx);
	bool is_right = false;
	if (duk_is_object(ctx, -1)) {
		duk_get_global_string(ctx, prototype_magic);
		duk_get_prop_string(ctx, -1, "constructor");
		is_right = duk_is_function(ctx, -1) && duk_instanceof(ctx, -3, -1);
		duk_pop_2(ctx);
	}
	Options options{};
	duk_size_t size = 0;
	void *stored = nullptr;
	if (is_right && duk_get_prop_string(ctx, -1, OPTIONS_MAGIC)) {
		stored = duk_get_buffer_data(ctx, -1, &size);
	} else {
		duk_push_undefined(ctx);
	}
	if (stored == nullptr || size != sizeof options) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "%s: called on something that isn't one", what);
	}
	memcpy(&options, stored, sizeof options);
	duk_pop_2(ctx);
	return options;
}

/* A getter that gives fn bound to this, the same function each time
 * (compare, format) */
static duk_ret_t push_bound(duk_context *ctx, duk_c_function fn, duk_idx_t arguments)
{
	duk_push_this(ctx);
	if (duk_get_prop_string(ctx, -1, BOUND_MAGIC)) {
		return 1;
	}
	duk_pop(ctx);
	duk_push_c_function(ctx, fn, arguments);
	duk_get_prop_string(ctx, -1, "bind");
	duk_dup(ctx, -2);
	duk_dup(ctx, -4);
	duk_call_method(ctx, 1);
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -4, BOUND_MAGIC);
	return 1;
}

static void define_method(duk_context *ctx, const char *name, duk_c_function fn, duk_idx_t arguments)
{
	duk_push_c_function(ctx, fn, arguments);
	duk_put_prop_string(ctx, -2, name);
}

static void define_getter(duk_context *ctx, const char *name, duk_c_function getter)
{
	duk_push_string(ctx, name);
	duk_push_c_function(ctx, getter, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

/* Pushes the well-known symbol Symbol.name */
static void push_symbol(duk_context *ctx, const char *name)
{
	duk_get_global_string(ctx, "Symbol");
	duk_get_prop_string(ctx, -1, name);
	duk_remove(ctx, -2);
}

/* obj[Symbol.toStringTag] = tag, for the object on top */
static void define_tag(duk_context *ctx, const char *tag)
{
	push_symbol(ctx, "toStringTag");
	duk_push_string(ctx, tag);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

static void put_string(duk_context *ctx, const char *name, const char *value)
{
	duk_push_string(ctx, value);
	duk_put_prop_string(ctx, -2, name);
}

static void put_number(duk_context *ctx, const char *name, double value)
{
	duk_push_number(ctx, value);
	duk_put_prop_string(ctx, -2, name);
}

static void put_boolean(duk_context *ctx, const char *name, bool value)
{
	duk_push_boolean(ctx, value);
	duk_put_prop_string(ctx, -2, name);
}

/* A string's code points (UTF-8 as the engine gives it; a lone surrogate
 * is a code point of its own) */
static std::u32string code_points_of(const char *text, size_t length)
{
	std::u32string code_points;
	size_t i = 0;
	while (i < length) {
		const auto byte = static_cast<unsigned char>(text[i]);
		const size_t size = byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
		char32_t code = size == 1 ? byte : size == 2 ? byte & 0x1F : size == 3 ? byte & 0x0F : byte & 0x07;
		for (size_t j = 1; j < size && i + j < length; j++) {
			code = code << 6 | (static_cast<unsigned char>(text[i + j]) & 0x3F);
		}
		code_points.push_back(code);
		i += size;
	}
	return code_points;
}

/* -- Intl.Collator ------------------------------------------------------------- */

struct CollatorOptions {
	intl::collation::Options compare;
	bool is_search;
};

static duk_ret_t collator_construct(duk_context *ctx)
{
	duk_set_top(ctx, 2);
	for_each_locale(ctx, 0, [](const char *, size_t) {});
	const duk_idx_t options = options_object(ctx, 1);
	CollatorOptions collator{};
	collator.is_search = string_option(ctx, options, "usage", {"sort", "search"}, 0) == 1;
	string_option(ctx, options, "localeMatcher", {"lookup", "best fit"}, 1);
	const int numeric = boolean_option(ctx, options, "numeric");
	collator.compare.is_numeric = numeric == 1;
	collator.compare.case_first = static_cast<intl::collation::CaseFirst>(
		string_option(ctx, options, "caseFirst", {"false", "upper", "lower"}, 0));
	collator.compare.sensitivity = static_cast<intl::collation::Sensitivity>(
		string_option(ctx, options, "sensitivity", {"base", "accent", "case", "variant"}, 3));
	collator.compare.ignores_punctuation = boolean_option(ctx, options, "ignorePunctuation") == 1;
	push_with_options(ctx, COLLATOR_PROTOTYPE_MAGIC, collator);
	return 1;
}

static int compare_arguments(duk_context *ctx, const intl::collation::Options &options)
{
	duk_size_t a_length = 0;
	duk_size_t b_length = 0;
	const char *a = duk_to_lstring(ctx, 0, &a_length);
	const char *b = duk_to_lstring(ctx, 1, &b_length);
	const std::u32string left = code_points_of(a, a_length);
	const std::u32string right = code_points_of(b, b_length);
	const int result = intl::collation::compare(left, right, options);
	return result < 0 ? -1 : result > 0 ? 1 : 0;
}

static duk_ret_t collator_compare_bound(duk_context *ctx)
{
	const auto collator = this_options<CollatorOptions>(ctx, COLLATOR_PROTOTYPE_MAGIC, "Intl.Collator compare");
	duk_set_top(ctx, 2);
	duk_to_string(ctx, 0);
	duk_to_string(ctx, 1);
	duk_push_int(ctx, compare_arguments(ctx, collator.compare));
	return 1;
}

static duk_ret_t collator_compare(duk_context *ctx)
{
	this_options<CollatorOptions>(ctx, COLLATOR_PROTOTYPE_MAGIC, "Intl.Collator.prototype.compare");
	return push_bound(ctx, collator_compare_bound, 2);
}

static duk_ret_t collator_resolved_options(duk_context *ctx)
{
	const auto collator = this_options<CollatorOptions>(ctx, COLLATOR_PROTOTYPE_MAGIC,
		"Intl.Collator.prototype.resolvedOptions");
	static const char *const SENSITIVITIES[] = {"base", "accent", "case", "variant"};
	static const char *const CASE_FIRSTS[] = {"false", "upper", "lower"};
	duk_push_object(ctx);
	put_string(ctx, "locale", LOCALE);
	put_string(ctx, "usage", collator.is_search ? "search" : "sort");
	put_string(ctx, "sensitivity", SENSITIVITIES[static_cast<int>(collator.compare.sensitivity)]);
	put_boolean(ctx, "ignorePunctuation", collator.compare.ignores_punctuation);
	put_string(ctx, "collation", "default");
	put_boolean(ctx, "numeric", collator.compare.is_numeric);
	put_string(ctx, "caseFirst", CASE_FIRSTS[static_cast<int>(collator.compare.case_first)]);
	return 1;
}

/* -- Intl.NumberFormat ----------------------------------------------------------- */

struct NumberFormatOptions {
	intl::numbers::Options format;
	bool is_grouping_auto;	/* useGrouping "auto" (formats as "always") */
};

static duk_ret_t number_format_construct(duk_context *ctx)
{
	duk_set_top(ctx, 2);
	for_each_locale(ctx, 0, [](const char *, size_t) {});
	const duk_idx_t options = options_object(ctx, 1);
	NumberFormatOptions number{};
	string_option(ctx, options, "localeMatcher", {"lookup", "best fit"}, 1);
	unsupported_option(ctx, options, "numberingSystem", "latn");
	const int style = string_option(ctx, options, "style", {"decimal", "percent", "currency", "unit"}, 0);
	if (style > 1) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl.NumberFormat: style %s isn't supported here",
			style == 2 ? "currency" : "unit");
	}
	number.format.style = static_cast<intl::numbers::Style>(style);
	unsupported_option(ctx, options, "notation", "standard");
	unsupported_option(ctx, options, "roundingMode", "halfExpand");
	number.format.minimum_integer_digits = number_option(ctx, options, "minimumIntegerDigits", 1, 21, 1);

	duk_get_prop_string(ctx, options, "minimumSignificantDigits");
	duk_get_prop_string(ctx, options, "maximumSignificantDigits");
	const bool is_significant = !duk_is_undefined(ctx, -1) || !duk_is_undefined(ctx, -2);
	duk_pop_2(ctx);
	if (is_significant) {
		number.format.minimum_significant_digits = number_option(ctx, options, "minimumSignificantDigits", 1, 21, 1);
		number.format.maximum_significant_digits = number_option(ctx, options, "maximumSignificantDigits",
			number.format.minimum_significant_digits, 21, 21);
	}
	const int default_maximum = style == 1 ? 0 : 3;
	duk_get_prop_string(ctx, options, "maximumFractionDigits");
	const bool has_maximum = !duk_is_undefined(ctx, -1);
	duk_pop(ctx);
	number.format.minimum_fraction_digits = number_option(ctx, options, "minimumFractionDigits", 0, 100, 0);
	number.format.maximum_fraction_digits = number_option(ctx, options, "maximumFractionDigits", 0, 100,
		number.format.minimum_fraction_digits > default_maximum ? number.format.minimum_fraction_digits : default_maximum);
	if (has_maximum && number.format.minimum_fraction_digits > number.format.maximum_fraction_digits) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl.NumberFormat: maximumFractionDigits is less than the minimum");
	}

	duk_get_prop_string(ctx, options, "useGrouping");
	if (duk_is_undefined(ctx, -1)) {
		number.format.grouping = intl::numbers::Grouping::ALWAYS;
		number.is_grouping_auto = true;
		duk_pop(ctx);
	} else if (duk_is_boolean(ctx, -1)) {
		number.format.grouping = duk_get_boolean(ctx, -1) ? intl::numbers::Grouping::ALWAYS : intl::numbers::Grouping::NONE;
		duk_pop(ctx);
	} else {
		duk_pop(ctx);
		const int grouping = string_option(ctx, options, "useGrouping", {"always", "auto", "min2", "true", "false"}, 1);
		number.format.grouping = grouping == 2 ? intl::numbers::Grouping::MIN2
			: grouping == 4 ? intl::numbers::Grouping::NONE : intl::numbers::Grouping::ALWAYS;
		number.is_grouping_auto = grouping == 1;
	}
	number.format.sign_display = static_cast<intl::numbers::SignDisplay>(string_option(ctx, options, "signDisplay",
		{"auto", "never", "always", "exceptZero", "negative"}, 0));
	push_with_options(ctx, NUMBER_FORMAT_PROTOTYPE_MAGIC, number);
	return 1;
}

static void push_formatted_number(duk_context *ctx, double value, const intl::numbers::Options &options)
{
	const std::string text = intl::numbers::format(value, options);
	duk_push_lstring(ctx, text.data(), text.size());
}

static duk_ret_t number_format_format_bound(duk_context *ctx)
{
	const auto number = this_options<NumberFormatOptions>(ctx, NUMBER_FORMAT_PROTOTYPE_MAGIC,
		"Intl.NumberFormat format");
	duk_set_top(ctx, 1);
	const double value = duk_to_number(ctx, 0);
	push_formatted_number(ctx, value, number.format);
	return 1;
}

static duk_ret_t number_format_format(duk_context *ctx)
{
	this_options<NumberFormatOptions>(ctx, NUMBER_FORMAT_PROTOTYPE_MAGIC, "Intl.NumberFormat.prototype.format");
	return push_bound(ctx, number_format_format_bound, 1);
}

static duk_ret_t number_format_resolved_options(duk_context *ctx)
{
	const auto number = this_options<NumberFormatOptions>(ctx, NUMBER_FORMAT_PROTOTYPE_MAGIC,
		"Intl.NumberFormat.prototype.resolvedOptions");
	static const char *const SIGN_DISPLAYS[] = {"auto", "never", "always", "exceptZero", "negative"};
	const intl::numbers::Options &format = number.format;
	duk_push_object(ctx);
	put_string(ctx, "locale", LOCALE);
	put_string(ctx, "numberingSystem", "latn");
	put_string(ctx, "style", format.style == intl::numbers::Style::PERCENT ? "percent" : "decimal");
	put_number(ctx, "minimumIntegerDigits", format.minimum_integer_digits);
	if (format.maximum_significant_digits > 0) {
		put_number(ctx, "minimumSignificantDigits", format.minimum_significant_digits);
		put_number(ctx, "maximumSignificantDigits", format.maximum_significant_digits);
	} else {
		put_number(ctx, "minimumFractionDigits", format.minimum_fraction_digits);
		put_number(ctx, "maximumFractionDigits", format.maximum_fraction_digits);
	}
	if (format.grouping == intl::numbers::Grouping::NONE) {
		put_boolean(ctx, "useGrouping", false);
	} else {
		put_string(ctx, "useGrouping", format.grouping == intl::numbers::Grouping::MIN2 ? "min2"
			: number.is_grouping_auto ? "auto" : "always");
	}
	put_string(ctx, "notation", "standard");
	put_string(ctx, "signDisplay", SIGN_DISPLAYS[static_cast<int>(format.sign_display)]);
	put_number(ctx, "roundingIncrement", 1);
	put_string(ctx, "roundingMode", "halfExpand");
	put_string(ctx, "roundingPriority", "auto");
	put_string(ctx, "trailingZeroDisplay", "auto");
	return 1;
}

/* -- Intl.DateTimeFormat ----------------------------------------------------------- */

struct DateTimeFormatOptions {
	intl::dates::Options format;
};

static duk_ret_t date_time_format_construct(duk_context *ctx)
{
	duk_set_top(ctx, 2);
	for_each_locale(ctx, 0, [](const char *, size_t) {});
	const duk_idx_t options = options_object(ctx, 1);
	DateTimeFormatOptions date{};
	intl::dates::Options &format = date.format;
	string_option(ctx, options, "localeMatcher", {"lookup", "best fit"}, 1);
	unsupported_option(ctx, options, "calendar", "gregory");
	unsupported_option(ctx, options, "numberingSystem", "latn");
	const int hour12 = boolean_option(ctx, options, "hour12");
	const int hour_cycle = string_option(ctx, options, "hourCycle", {"h11", "h12", "h23", "h24"}, 1);
	if (hour_cycle == 0 || hour_cycle == 3) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl.DateTimeFormat: hourCycle %s isn't supported here",
			hour_cycle == 0 ? "h11" : "h24");
	}
	format.is_hour12 = hour12 != -1 ? hour12 == 1 : hour_cycle == 1;

	duk_get_prop_string(ctx, options, "timeZone");
	if (!duk_is_undefined(ctx, -1)) {
		const char *zone = duk_to_string(ctx, -1);
		if (strcasecmp(zone, "UTC") != 0 && strcasecmp(zone, "Etc/UTC") != 0 && strcasecmp(zone, "GMT") != 0 &&
			strcasecmp(zone, "Etc/GMT") != 0) {
			return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl.DateTimeFormat: time zone %s isn't supported here (only UTC)",
				zone);
		}
	}
	duk_pop(ctx);

	static constexpr intl::dates::Width NAMES[] = {intl::dates::Width::NARROW, intl::dates::Width::SHORT, intl::dates::Width::LONG};
	static constexpr intl::dates::Width NUMBERS[] = {intl::dates::Width::NUMERIC, intl::dates::Width::TWO_DIGIT};
	static constexpr intl::dates::Width MONTHS[] = {intl::dates::Width::NUMERIC, intl::dates::Width::TWO_DIGIT, intl::dates::Width::NARROW, intl::dates::Width::SHORT, intl::dates::Width::LONG};
	const auto component = [ctx, options](const char *name, bool is_name) {
		const int index = is_name ? string_option(ctx, options, name, {"narrow", "short", "long"}, -1)
			: string_option(ctx, options, name, {"numeric", "2-digit"}, -1);
		return index < 0 ? intl::dates::Width::NONE : is_name ? NAMES[index] : NUMBERS[index];
	};
	format.weekday = component("weekday", true);
	unsupported_option(ctx, options, "era", nullptr);
	format.year = component("year", false);
	const int month = string_option(ctx, options, "month", {"numeric", "2-digit", "narrow", "short", "long"}, -1);
	format.month = month < 0 ? intl::dates::Width::NONE : MONTHS[month];
	format.day = component("day", false);
	unsupported_option(ctx, options, "dayPeriod", nullptr);
	format.hour = component("hour", false);
	format.minute = component("minute", false);
	format.second = component("second", false);
	unsupported_option(ctx, options, "fractionalSecondDigits", nullptr);
	unsupported_option(ctx, options, "timeZoneName", nullptr);
	string_option(ctx, options, "formatMatcher", {"basic", "best fit"}, 1);
	format.date_style = static_cast<intl::dates::Style>(
		string_option(ctx, options, "dateStyle", {"none", "full", "long", "medium", "short"}, 0));
	format.time_style = static_cast<intl::dates::Style>(
		string_option(ctx, options, "timeStyle", {"none", "full", "long", "medium", "short"}, 0));
	const bool has_component = format.weekday != intl::dates::Width::NONE || format.year != intl::dates::Width::NONE ||
		format.month != intl::dates::Width::NONE || format.day != intl::dates::Width::NONE || format.hour != intl::dates::Width::NONE ||
		format.minute != intl::dates::Width::NONE || format.second != intl::dates::Width::NONE;
	if (has_component && (format.date_style != intl::dates::Style::NONE || format.time_style != intl::dates::Style::NONE)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl.DateTimeFormat: dateStyle and timeStyle can't go with components");
	}
	format = intl::dates::with_defaults(format);
	push_with_options(ctx, DATE_TIME_FORMAT_PROTOTYPE_MAGIC, date);
	return 1;
}

static void push_formatted_date(duk_context *ctx, double time, const intl::dates::Options &options)
{
	const std::string text = intl::dates::format(time, options);
	duk_push_lstring(ctx, text.data(), text.size());
}

static duk_ret_t date_time_format_format_bound(duk_context *ctx)
{
	const auto date = this_options<DateTimeFormatOptions>(ctx, DATE_TIME_FORMAT_PROTOTYPE_MAGIC,
		"Intl.DateTimeFormat format");
	duk_set_top(ctx, 1);
	double time = 0;
	if (duk_is_undefined(ctx, 0)) {
		duk_get_global_string(ctx, "Date");
		duk_get_prop_string(ctx, -1, "now");
		duk_dup(ctx, -2);
		duk_call_method(ctx, 0);
		time = duk_to_number(ctx, -1);
		duk_pop_2(ctx);
	} else {
		time = duk_to_number(ctx, 0);
	}
	if (!std::isfinite(time) || std::fabs(time) > 8.64e15) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Invalid time value");
	}
	push_formatted_date(ctx, std::trunc(time), date.format);
	return 1;
}

static duk_ret_t date_time_format_format(duk_context *ctx)
{
	this_options<DateTimeFormatOptions>(ctx, DATE_TIME_FORMAT_PROTOTYPE_MAGIC, "Intl.DateTimeFormat.prototype.format");
	return push_bound(ctx, date_time_format_format_bound, 1);
}

static duk_ret_t date_time_format_resolved_options(duk_context *ctx)
{
	const auto date = this_options<DateTimeFormatOptions>(ctx, DATE_TIME_FORMAT_PROTOTYPE_MAGIC,
		"Intl.DateTimeFormat.prototype.resolvedOptions");
	static const char *const WIDTHS[] = {"", "numeric", "2-digit", "narrow", "short", "long"};
	static const char *const STYLES[] = {"", "full", "long", "medium", "short"};
	const intl::dates::Options &format = date.format;
	duk_push_object(ctx);
	put_string(ctx, "locale", LOCALE);
	put_string(ctx, "calendar", "gregory");
	put_string(ctx, "numberingSystem", "latn");
	put_string(ctx, "timeZone", "UTC");
	if (format.hour != intl::dates::Width::NONE || format.time_style != intl::dates::Style::NONE) {
		put_string(ctx, "hourCycle", format.is_hour12 ? "h12" : "h23");
		put_boolean(ctx, "hour12", format.is_hour12);
	}
	const auto component = [ctx](const char *name, intl::dates::Width width) {
		if (width != intl::dates::Width::NONE) {
			put_string(ctx, name, WIDTHS[static_cast<int>(width)]);
		}
	};
	component("weekday", format.weekday);
	component("year", format.year);
	component("month", format.month);
	component("day", format.day);
	component("hour", format.hour);
	component("minute", format.minute);
	component("second", format.second);
	if (format.date_style != intl::dates::Style::NONE) {
		put_string(ctx, "dateStyle", STYLES[static_cast<int>(format.date_style)]);
	}
	if (format.time_style != intl::dates::Style::NONE) {
		put_string(ctx, "timeStyle", STYLES[static_cast<int>(format.time_style)]);
	}
	return 1;
}

/* -- Intl.Segmenter ------------------------------------------------------------ */

struct SegmenterOptions {
	int reserved;	/* granularity: only grapheme */
};

/* Where a cluster starts: in UTF-16 code units, and in the UTF-8 bytes */
struct ClusterStart {
	uint32_t index;
	uint32_t byte;
};

static duk_ret_t segmenter_construct(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl.Segmenter: use new");
	}
	duk_set_top(ctx, 2);
	for_each_locale(ctx, 0, [](const char *, size_t) {});
	const duk_idx_t options = options_object(ctx, 1);
	string_option(ctx, options, "localeMatcher", {"lookup", "best fit"}, 1);
	const int granularity = string_option(ctx, options, "granularity", {"grapheme", "word", "sentence"}, 0);
	if (granularity != 0) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "Intl.Segmenter: granularity %s isn't supported here",
			granularity == 1 ? "word" : "sentence");
	}
	push_with_options(ctx, SEGMENTER_PROTOTYPE_MAGIC, SegmenterOptions{});
	return 1;
}

static duk_ret_t segmenter_resolved_options(duk_context *ctx)
{
	this_options<SegmenterOptions>(ctx, SEGMENTER_PROTOTYPE_MAGIC, "Intl.Segmenter.prototype.resolvedOptions");
	duk_push_object(ctx);
	put_string(ctx, "locale", LOCALE);
	put_string(ctx, "granularity", "grapheme");
	return 1;
}

/* The clusters of the UTF-8 text, and the end (its length in both) last */
static std::vector<ClusterStart> clusters_of(const char *text, size_t length)
{
	const std::u32string code_points = code_points_of(text, length);
	const std::vector<std::size_t> starts = intl::graphemes::cluster_starts(code_points);
	std::vector<ClusterStart> clusters;
	clusters.reserve(starts.size() + 1);
	uint32_t index = 0;
	uint32_t byte = 0;
	std::size_t next = 0;
	for (std::size_t i = 0; i <= code_points.size(); i++) {
		if (i == code_points.size() || (next < starts.size() && starts[next] == i)) {
			clusters.push_back({.index = index, .byte = byte});
			next++;
		}
		if (i < code_points.size()) {
			const char32_t code = code_points[i];
			index += code >= 0x10000 ? 2 : 1;
			byte += code < 0x80 ? 1 : code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
		}
	}
	if (code_points.empty()) {
		clusters.assign(1, {.index = 0, .byte = 0});
	}
	return clusters;
}

/* Stores the clusters on the Segments object on top */
static void store_clusters(duk_context *ctx, const char *text, size_t length)
{
	const std::vector<ClusterStart> clusters = clusters_of(text, length);
	void *stored = duk_push_buffer(ctx, clusters.size() * sizeof(ClusterStart), false);
	memcpy(stored, clusters.data(), clusters.size() * sizeof(ClusterStart));
	duk_put_prop_string(ctx, -2, CLUSTERS_MAGIC);
}

/* segment(string): a Segments object */
static duk_ret_t segmenter_segment(duk_context *ctx)
{
	this_options<SegmenterOptions>(ctx, SEGMENTER_PROTOTYPE_MAGIC, "Intl.Segmenter.prototype.segment");
	duk_set_top(ctx, 1);
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	duk_push_object(ctx);
	duk_get_global_string(ctx, SEGMENTS_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, 0);
	duk_put_prop_string(ctx, -2, INPUT_MAGIC);
	void *bytes = duk_push_buffer(ctx, length, false);
	memcpy(bytes, text, length);
	duk_put_prop_string(ctx, -2, BYTES_MAGIC);
	store_clusters(ctx, static_cast<const char *>(bytes), length);
	return 1;
}

/* The clusters and bytes of the Segments object at idx; a TypeError if it
 * isn't one */
static const ClusterStart *segments_of(duk_context *ctx, duk_idx_t idx, size_t *count, const char **bytes)
{
	idx = duk_normalize_index(ctx, idx);
	duk_size_t size = 0;
	duk_size_t byte_count = 0;
	const ClusterStart *clusters = nullptr;
	if (duk_is_object(ctx, idx) && duk_get_prop_string(ctx, idx, CLUSTERS_MAGIC)) {
		clusters = static_cast<const ClusterStart *>(duk_get_buffer_data(ctx, -1, &size));
	}
	duk_pop(ctx);
	duk_get_prop_string(ctx, idx, BYTES_MAGIC);
	*bytes = static_cast<const char *>(duk_get_buffer_data(ctx, -1, &byte_count));
	duk_pop(ctx);
	if (clusters == nullptr || size < sizeof(ClusterStart)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl.Segmenter: not a Segments object");
	}
	*count = size / sizeof(ClusterStart) - 1;
	return clusters;
}

/* Pushes the segment data of cluster i of the Segments object at idx:
 * {segment, index, input} */
static void push_segment(duk_context *ctx, duk_idx_t idx, const ClusterStart *clusters, size_t i, const char *bytes)
{
	idx = duk_normalize_index(ctx, idx);
	duk_push_object(ctx);
	duk_push_lstring(ctx, bytes + clusters[i].byte, clusters[i + 1].byte - clusters[i].byte);
	duk_put_prop_string(ctx, -2, "segment");
	put_number(ctx, "index", clusters[i].index);
	duk_get_prop_string(ctx, idx, INPUT_MAGIC);
	duk_put_prop_string(ctx, -2, "input");
}

/* containing(index): the segment with the code unit at index */
static duk_ret_t segments_containing(duk_context *ctx)
{
	duk_set_top(ctx, 1);
	duk_push_this(ctx);
	size_t count = 0;
	const char *bytes = nullptr;
	const ClusterStart *clusters = segments_of(ctx, -1, &count, &bytes);
	double index = duk_to_number(ctx, 0);
	index = std::isnan(index) ? 0 : std::trunc(index);
	if (index < 0 || index >= clusters[count].index) {
		duk_push_undefined(ctx);
		return 1;
	}
	size_t low = 0;
	size_t high = count;
	while (high - low > 1) {
		const size_t middle = (low + high) / 2;
		if (clusters[middle].index <= index) {
			low = middle;
		} else {
			high = middle;
		}
	}
	push_segment(ctx, -1, clusters, low, bytes);
	return 1;
}

/* [Symbol.iterator](): a segment iterator */
static duk_ret_t segments_iterator(duk_context *ctx)
{
	duk_push_this(ctx);
	size_t count = 0;
	const char *bytes = nullptr;
	segments_of(ctx, -1, &count, &bytes);
	duk_push_object(ctx);
	duk_get_global_string(ctx, ITERATOR_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, SEGMENTS_MAGIC);
	duk_push_uint(ctx, 0);
	duk_put_prop_string(ctx, -2, NEXT_MAGIC);
	return 1;
}

/* The segment iterator's next() */
static duk_ret_t iterator_next(duk_context *ctx)
{
	duk_push_this(ctx);
	if (!duk_is_object(ctx, -1) || !duk_get_prop_string(ctx, -1, SEGMENTS_MAGIC)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Intl.Segmenter: not a segment iterator");
	}
	size_t count = 0;
	const char *bytes = nullptr;
	const ClusterStart *clusters = segments_of(ctx, -1, &count, &bytes);
	duk_get_prop_string(ctx, -2, NEXT_MAGIC);
	const size_t next = duk_get_uint(ctx, -1);
	duk_pop(ctx);
	duk_push_object(ctx);
	if (next >= count) {
		duk_push_undefined(ctx);
		duk_put_prop_string(ctx, -2, "value");
		put_boolean(ctx, "done", true);
		return 1;
	}
	push_segment(ctx, -2, clusters, next, bytes);
	duk_put_prop_string(ctx, -2, "value");
	put_boolean(ctx, "done", false);
	duk_push_uint(ctx, static_cast<duk_uint_t>(next + 1));
	duk_put_prop_string(ctx, -4, NEXT_MAGIC);
	return 1;
}

static duk_ret_t return_this(duk_context *ctx)
{
	duk_push_this(ctx);
	return 1;
}

/* -- Installing ------------------------------------------------------------------- */

/* Makes a constructor with its prototype (its members added by add) as
 * Intl.name; the prototype also goes under prototype_magic */
template <typename AddMembers>
static void install_constructor(duk_context *ctx, duk_idx_t intl, const char *name, duk_c_function construct,
	const char *prototype_magic, const char *tag, const AddMembers &add)
{
	intl = duk_normalize_index(ctx, intl);
	duk_push_c_function(ctx, construct, 2);
	define_method(ctx, "supportedLocalesOf", supported_locales_of, 1);
	duk_push_object(ctx);
	add();
	define_tag(ctx, tag);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, prototype_magic);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_prop_string(ctx, intl, name);
}

} // namespace intl_object

void dukky_intl_install(duk_context *ctx)
{
	duk_push_object(ctx);
	intl_object::define_tag(ctx, "Intl");
	intl_object::install_constructor(ctx, -1, "Collator", intl_object::collator_construct, COLLATOR_PROTOTYPE_MAGIC,
		"Intl.Collator", [ctx] {
			intl_object::define_getter(ctx, "compare", intl_object::collator_compare);
			intl_object::define_method(ctx, "resolvedOptions", intl_object::collator_resolved_options, 0);
		});
	intl_object::install_constructor(ctx, -1, "NumberFormat", intl_object::number_format_construct,
		NUMBER_FORMAT_PROTOTYPE_MAGIC, "Intl.NumberFormat", [ctx] {
			intl_object::define_getter(ctx, "format", intl_object::number_format_format);
			intl_object::define_method(ctx, "resolvedOptions", intl_object::number_format_resolved_options, 0);
		});
	intl_object::install_constructor(ctx, -1, "DateTimeFormat", intl_object::date_time_format_construct,
		DATE_TIME_FORMAT_PROTOTYPE_MAGIC, "Intl.DateTimeFormat", [ctx] {
			intl_object::define_getter(ctx, "format", intl_object::date_time_format_format);
			intl_object::define_method(ctx, "resolvedOptions", intl_object::date_time_format_resolved_options, 0);
		});
	intl_object::install_constructor(ctx, -1, "Segmenter", intl_object::segmenter_construct, SEGMENTER_PROTOTYPE_MAGIC,
		"Intl.Segmenter", [ctx] {
			intl_object::define_method(ctx, "segment", intl_object::segmenter_segment, 1);
			intl_object::define_method(ctx, "resolvedOptions", intl_object::segmenter_resolved_options, 0);
		});
	duk_put_global_string(ctx, "Intl");

	/* %SegmentsPrototype% and %SegmentIteratorPrototype% */
	duk_push_object(ctx);
	intl_object::define_method(ctx, "containing", intl_object::segments_containing, 1);
	intl_object::push_symbol(ctx, "iterator");
	duk_push_c_function(ctx, intl_object::segments_iterator, 0);
	duk_put_prop(ctx, -3);
	duk_put_global_string(ctx, SEGMENTS_PROTOTYPE_MAGIC);
	duk_push_object(ctx);
	intl_object::define_method(ctx, "next", intl_object::iterator_next, 0);
	intl_object::push_symbol(ctx, "iterator");
	duk_push_c_function(ctx, intl_object::return_this, 0);
	duk_put_prop(ctx, -3);
	intl_object::define_tag(ctx, "Segmenter String Iterator");
	duk_put_global_string(ctx, ITERATOR_PROTOTYPE_MAGIC);
}
