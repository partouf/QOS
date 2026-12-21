/* NetSurf on QOS: URL and URLSearchParams (the WHATWG URL Standard's API)
 * on dukky_url_parser.cpp. Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh.
 *
 * A URL object keeps its URL serialized (it parses back the same, as the
 * standard has it) and its URLSearchParams; a URLSearchParams keeps its
 * list as an array of [name, value] and its URL, if any. Duktape's errors
 * leave frames with longjmp: no C++ object with a destructor is alive where
 * one can be thrown or a script runs (the C++ is in blocks of its own). */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>

#include "dukky_url_parser.h"

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "javascript/duktape/dukky.h"
}

/* On a URL: its URL serialized */
#define HREF_MAGIC MAGIC(URL_HREF)
/* On a URL: its URLSearchParams */
#define SEARCH_PARAMS_MAGIC MAGIC(URL_SEARCH_PARAMS)
/* On a URLSearchParams: its list, an array of [name, value] */
#define LIST_MAGIC MAGIC(URL_SEARCH_PARAMS_LIST)
/* On a URLSearchParams: its URL, if any */
#define URL_MAGIC MAGIC(URL_SEARCH_PARAMS_URL)
/* On an iterator: its URLSearchParams, index and kind */
#define ITERATED_MAGIC MAGIC(URL_ITERATED)
#define INDEX_MAGIC MAGIC(URL_ITERATOR_INDEX)
#define KIND_MAGIC MAGIC(URL_ITERATOR_KIND)
/* On the global object: the prototypes */
#define URL_PROTOTYPE_MAGIC MAGIC(URL_PROTOTYPE)
#define PARAMS_PROTOTYPE_MAGIC MAGIC(URL_SEARCH_PARAMS_PROTOTYPE)
#define ITERATOR_PROTOTYPE_MAGIC MAGIC(URL_SEARCH_PARAMS_ITERATOR_PROTOTYPE)

namespace url_api {

/* The text of the value at idx (ToString: may throw) */
static std::string_view text_of(duk_context *ctx, duk_idx_t idx)
{
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, idx, &length);
	return std::string_view(text, length);
}

static void push_text(duk_context *ctx, const std::string &text)
{
	duk_push_lstring(ctx, text.data(), text.size());
}

/* The URL record of the URL object at idx (it parses: it was serialized) */
static url::Record record_of(duk_context *ctx, duk_idx_t idx)
{
	duk_get_prop_string(ctx, idx, HREF_MAGIC);
	duk_size_t length = 0;
	const char *href = duk_get_lstring(ctx, -1, &length);
	std::optional<url::Record> record = url::parse(std::string_view(href != nullptr ? href : "", length));
	duk_pop(ctx);
	return record ? std::move(*record) : url::Record();
}

static void store_record(duk_context *ctx, duk_idx_t idx, const url::Record &record)
{
	idx = duk_normalize_index(ctx, idx);
	push_text(ctx, url::serialize(record));
	duk_put_prop_string(ctx, idx, HREF_MAGIC);
}

/* The list of the URLSearchParams at idx */
static url::Pairs pairs_of(duk_context *ctx, duk_idx_t idx)
{
	url::Pairs pairs;
	duk_get_prop_string(ctx, idx, LIST_MAGIC);
	duk_size_t count = duk_is_object(ctx, -1) ? duk_get_length(ctx, -1) : 0;
	for (duk_size_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(i));
		duk_get_prop_index(ctx, -1, 0);
		duk_get_prop_index(ctx, -2, 1);
		duk_size_t name_length = 0;
		duk_size_t value_length = 0;
		const char *name = duk_get_lstring(ctx, -2, &name_length);
		const char *value = duk_get_lstring(ctx, -1, &value_length);
		pairs.emplace_back(std::string(name != nullptr ? name : "", name_length),
			std::string(value != nullptr ? value : "", value_length));
		duk_pop_3(ctx);
	}
	duk_pop(ctx);
	return pairs;
}

static void store_pairs(duk_context *ctx, duk_idx_t idx, const url::Pairs &pairs)
{
	idx = duk_normalize_index(ctx, idx);
	duk_push_array(ctx);
	duk_uarridx_t at = 0;
	for (const auto &[name, value] : pairs) {
		duk_push_array(ctx);
		push_text(ctx, name);
		duk_put_prop_index(ctx, -2, 0);
		push_text(ctx, value);
		duk_put_prop_index(ctx, -2, 1);
		duk_put_prop_index(ctx, -2, at++);
	}
	duk_put_prop_string(ctx, idx, LIST_MAGIC);
}

/* The URLSearchParams' update steps: its URL's query follows its list */
static void update(duk_context *ctx, duk_idx_t params)
{
	params = duk_normalize_index(ctx, params);
	duk_get_prop_string(ctx, params, URL_MAGIC);
	if (duk_is_object(ctx, -1)) {
		url::Record record = record_of(ctx, -1);
		std::string query = url::serialize_form(pairs_of(ctx, params));
		if (query.empty()) {
			record.query.reset();
			url::strip_trailing_spaces_from_opaque_path(record);
		} else {
			record.query = std::move(query);
		}
		store_record(ctx, -1, record);
	}
	duk_pop(ctx);
}

/* A new URLSearchParams with the list of query, at the top */
static void push_params(duk_context *ctx, const std::string &query)
{
	duk_push_object(ctx);
	duk_get_global_string(ctx, PARAMS_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	store_pairs(ctx, -1, url::parse_form(query));
}

/* After the URL at idx changed its query: its URLSearchParams' list */
static void refresh_params(duk_context *ctx, duk_idx_t idx)
{
	idx = duk_normalize_index(ctx, idx);
	duk_get_prop_string(ctx, idx, SEARCH_PARAMS_MAGIC);
	if (duk_is_object(ctx, -1)) {
		url::Record record = record_of(ctx, idx);
		store_pairs(ctx, -1, url::parse_form(record.query.value_or("")));
	}
	duk_pop(ctx);
}

/* Makes the object at idx a URL of url's text against base's, if base_idx
 * isn't 0 (the base is argument 1, never 0); false if either doesn't
 * parse */
static bool initialise_url(duk_context *ctx, duk_idx_t idx, duk_idx_t url_idx, duk_idx_t base_idx)
{
	idx = duk_normalize_index(ctx, idx);
	std::string_view input = text_of(ctx, url_idx);
	std::string_view base_text = base_idx != 0 ? text_of(ctx, base_idx) : std::string_view();
	std::string query;
	bool ok = false;
	{
		std::optional<url::Record> base;
		if (base_idx != 0) {
			base = url::parse(url::scalar_value_string(base_text));
		}
		if (base_idx == 0 || base) {
			std::optional<url::Record> record =
				url::parse(url::scalar_value_string(input), base ? &*base : nullptr);
			if (record) {
				ok = true;
				query = record->query.value_or("");
				store_record(ctx, idx, *record);
			}
		}
	}
	if (ok) {
		push_params(ctx, query);
		duk_dup(ctx, idx);
		duk_put_prop_string(ctx, -2, URL_MAGIC);
		duk_put_prop_string(ctx, idx, SEARCH_PARAMS_MAGIC);
	}
	return ok;
}

/* The base argument's index, or 0 if there's none */
static duk_idx_t base_argument(duk_context *ctx)
{
	return duk_get_top(ctx) >= 2 && !duk_is_undefined(ctx, 1) ? 1 : 0;
}

/* new URL(url, base) */
static duk_ret_t construct_url(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URL: use new");
	}
	if (duk_get_top(ctx) < 1) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URL: a URL is needed");
	}
	duk_idx_t base = base_argument(ctx);
	duk_push_this(ctx);
	if (!initialise_url(ctx, -1, 0, base)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Invalid URL");
	}
	return 0;
}

/* URL.parse(url, base): a URL, or null */
static duk_ret_t parse_url(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URL.parse: a URL is needed");
	}
	duk_idx_t base = base_argument(ctx);
	duk_push_object(ctx);
	duk_get_global_string(ctx, URL_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	if (!initialise_url(ctx, -1, 0, base)) {
		duk_push_null(ctx);
	}
	return 1;
}

/* URL.canParse(url, base) */
static duk_ret_t can_parse_url(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URL.canParse: a URL is needed");
	}
	duk_idx_t base_idx = base_argument(ctx);
	std::string_view input = text_of(ctx, 0);
	std::string_view base_text = base_idx != 0 ? text_of(ctx, base_idx) : std::string_view();
	bool ok = false;
	{
		std::optional<url::Record> base;
		if (base_idx != 0) {
			base = url::parse(url::scalar_value_string(base_text));
		}
		ok = (base_idx == 0 || base) &&
			url::parse(url::scalar_value_string(input), base ? &*base : nullptr).has_value();
	}
	duk_push_boolean(ctx, ok);
	return 1;
}

/* this: a URL, or a TypeError */
static void require_url(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, HREF_MAGIC);
	bool is_url = duk_is_string(ctx, -1);
	duk_pop(ctx);
	if (!is_url) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a URL");
	}
}

template <url::Component component>
static duk_ret_t get_component(duk_context *ctx)
{
	require_url(ctx);
	{
		push_text(ctx, url::get(record_of(ctx, -1), component));
	}
	return 1;
}

template <url::Component component>
static duk_ret_t set_component(duk_context *ctx)
{
	std::string_view value = text_of(ctx, 0);
	require_url(ctx);
	{
		url::Record record = record_of(ctx, -1);
		url::set(record, component, value);
		store_record(ctx, -1, record);
	}
	if (component == url::Component::SEARCH) {
		refresh_params(ctx, -1);
	}
	return 0;
}

/* href's setter: a URL that doesn't parse is a TypeError */
static duk_ret_t set_href(duk_context *ctx)
{
	std::string_view value = text_of(ctx, 0);
	require_url(ctx);
	bool ok = false;
	{
		std::optional<url::Record> record = url::parse(url::scalar_value_string(value));
		if (record) {
			ok = true;
			store_record(ctx, -1, *record);
		}
	}
	if (!ok) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Invalid URL");
	}
	refresh_params(ctx, -1);
	return 0;
}

static duk_ret_t get_search_params(duk_context *ctx)
{
	require_url(ctx);
	duk_get_prop_string(ctx, -1, SEARCH_PARAMS_MAGIC);
	return 1;
}

/* -- URLSearchParams ------------------------------------------------------ */

/* The list of the init argument at 0: a string, pairs, or a record */
static void initialise_params(duk_context *ctx)
{
	/* ... this */
	duk_idx_t self = duk_get_top(ctx) - 1;
	if (duk_get_top(ctx) < 2 || duk_is_undefined(ctx, 0)) {
		store_pairs(ctx, self, url::Pairs());
		return;
	}
	if (!duk_is_object(ctx, 0) || duk_is_function(ctx, 0)) {
		std::string_view text = text_of(ctx, 0);
		if (!text.empty() && text[0] == '?') {
			text.remove_prefix(1);
		}
		{
			store_pairs(ctx, self, url::parse_form(text));
		}
		return;
	}
	/* an iterable: pairs (Array.from of it, and of each) */
	duk_get_global_string(ctx, "Symbol");
	duk_get_prop_string(ctx, -1, "iterator");
	duk_remove(ctx, -2);
	duk_get_prop(ctx, 0);
	bool is_iterable = !duk_is_undefined(ctx, -1) && !duk_is_null(ctx, -1);
	duk_pop(ctx);
	duk_push_array(ctx);
	duk_idx_t pairs = duk_get_top(ctx) - 1;
	if (is_iterable) {
		duk_get_global_string(ctx, "Array");
		duk_get_prop_string(ctx, -1, "from");
		duk_insert(ctx, -2);
		duk_dup(ctx, 0);
		duk_call_method(ctx, 1);
		/* ... pairs items */
		duk_size_t count = duk_get_length(ctx, -1);
		for (duk_size_t i = 0; i < count; i++) {
			duk_get_global_string(ctx, "Array");
			duk_get_prop_string(ctx, -1, "from");
			duk_insert(ctx, -2);
			duk_get_prop_index(ctx, -3, static_cast<duk_uarridx_t>(i));
			if (!duk_is_object(ctx, -1)) {
				duk_error(ctx, DUK_ERR_TYPE_ERROR, "URLSearchParams: a pair isn't a sequence");
			}
			duk_call_method(ctx, 1);
			if (duk_get_length(ctx, -1) != 2) {
				duk_error(ctx, DUK_ERR_TYPE_ERROR, "URLSearchParams: a pair needs a name and a value");
			}
			duk_get_prop_index(ctx, -1, 0);
			duk_to_lstring(ctx, -1, nullptr);
			duk_put_prop_index(ctx, -2, 0);
			duk_get_prop_index(ctx, -1, 1);
			duk_to_lstring(ctx, -1, nullptr);
			duk_put_prop_index(ctx, -2, 1);
			duk_put_prop_index(ctx, pairs, static_cast<duk_uarridx_t>(i));
		}
		duk_pop(ctx);
	} else {
		/* a record: its own enumerable string keys */
		duk_get_global_string(ctx, "Object");
		duk_get_prop_string(ctx, -1, "keys");
		duk_insert(ctx, -2);
		duk_dup(ctx, 0);
		duk_call_method(ctx, 1);
		duk_size_t count = duk_get_length(ctx, -1);
		for (duk_size_t i = 0; i < count; i++) {
			duk_push_array(ctx);
			duk_get_prop_index(ctx, -2, static_cast<duk_uarridx_t>(i));
			duk_dup(ctx, -1);
			duk_put_prop_index(ctx, -3, 0);
			duk_get_prop(ctx, 0);
			duk_to_lstring(ctx, -1, nullptr);
			duk_put_prop_index(ctx, -2, 1);
			duk_put_prop_index(ctx, pairs, static_cast<duk_uarridx_t>(i));
		}
		duk_pop(ctx);
	}
	/* USVStrings: the names and values as scalar value strings */
	{
		duk_put_prop_string(ctx, self, LIST_MAGIC);
		url::Pairs list = pairs_of(ctx, self);
		for (auto &[name, value] : list) {
			name = url::scalar_value_string(name);
			value = url::scalar_value_string(value);
		}
		store_pairs(ctx, self, list);
	}
}

/* new URLSearchParams(init) */
static duk_ret_t construct_params(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URLSearchParams: use new");
	}
	duk_push_this(ctx);
	initialise_params(ctx);
	return 0;
}

/* this: a URLSearchParams, or a TypeError */
static void require_params(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, LIST_MAGIC);
	bool is_params = duk_is_object(ctx, -1);
	duk_pop(ctx);
	if (!is_params) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a URLSearchParams");
	}
}

/* The first count arguments as strings (ToString, which may throw), in
 * their places; a TypeError if there are fewer */
static void require_arguments(duk_context *ctx, duk_idx_t count)
{
	if (duk_get_top(ctx) < count) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "URLSearchParams: %d arguments are needed", static_cast<int>(count));
	}
	for (duk_idx_t i = 0; i < count; i++) {
		duk_to_lstring(ctx, i, nullptr);
	}
}

/* Argument idx (made a string already) as a scalar value string */
static std::string argument(duk_context *ctx, duk_idx_t idx)
{
	duk_size_t length = 0;
	const char *text = duk_get_lstring(ctx, idx, &length);
	return url::scalar_value_string(std::string_view(text != nullptr ? text : "", length));
}

static duk_ret_t params_append(duk_context *ctx)
{
	require_arguments(ctx, 2);
	require_params(ctx);
	{
		std::string name = argument(ctx, 0);
		std::string value = argument(ctx, 1);
		url::Pairs pairs = pairs_of(ctx, -1);
		pairs.emplace_back(std::move(name), std::move(value));
		store_pairs(ctx, -1, pairs);
	}
	update(ctx, -1);
	return 0;
}

/* delete(name, value) and has(name, value): the pairs named name (with
 * that value, if it's given) */
static bool is_match(const std::pair<std::string, std::string> &pair, const std::string &name,
	const std::string *value)
{
	return pair.first == name && (value == nullptr || pair.second == *value);
}

static duk_ret_t params_delete(duk_context *ctx)
{
	bool has_value = duk_get_top(ctx) >= 2 && !duk_is_undefined(ctx, 1);
	require_arguments(ctx, has_value ? 2 : 1);
	require_params(ctx);
	{
		std::string name = argument(ctx, 0);
		std::string value = has_value ? argument(ctx, 1) : std::string();
		url::Pairs pairs = pairs_of(ctx, -1);
		std::erase_if(pairs, [&](const auto &pair) { return is_match(pair, name, has_value ? &value : nullptr); });
		store_pairs(ctx, -1, pairs);
	}
	update(ctx, -1);
	return 0;
}

static duk_ret_t params_has(duk_context *ctx)
{
	bool has_value = duk_get_top(ctx) >= 2 && !duk_is_undefined(ctx, 1);
	require_arguments(ctx, has_value ? 2 : 1);
	require_params(ctx);
	bool found = false;
	{
		std::string name = argument(ctx, 0);
		std::string value = has_value ? argument(ctx, 1) : std::string();
		url::Pairs pairs = pairs_of(ctx, -1);
		found = std::any_of(pairs.begin(), pairs.end(),
			[&](const auto &pair) { return is_match(pair, name, has_value ? &value : nullptr); });
	}
	duk_push_boolean(ctx, found);
	return 1;
}

static duk_ret_t params_get(duk_context *ctx)
{
	require_arguments(ctx, 1);
	require_params(ctx);
	bool found = false;
	{
		std::string name = argument(ctx, 0);
		for (const auto &[pair_name, value] : pairs_of(ctx, -1)) {
			if (pair_name == name) {
				push_text(ctx, value);
				found = true;
				break;
			}
		}
	}
	if (!found) {
		duk_push_null(ctx);
	}
	return 1;
}

static duk_ret_t params_get_all(duk_context *ctx)
{
	require_arguments(ctx, 1);
	require_params(ctx);
	duk_push_array(ctx);
	{
		std::string name = argument(ctx, 0);
		duk_uarridx_t at = 0;
		for (const auto &[pair_name, value] : pairs_of(ctx, -2)) {
			if (pair_name == name) {
				push_text(ctx, value);
				duk_put_prop_index(ctx, -2, at++);
			}
		}
	}
	return 1;
}

/* set(name, value): the first pair named name gets value, the others go */
static duk_ret_t params_set(duk_context *ctx)
{
	require_arguments(ctx, 2);
	require_params(ctx);
	{
		std::string name = argument(ctx, 0);
		std::string value = argument(ctx, 1);
		url::Pairs pairs = pairs_of(ctx, -1);
		url::Pairs result;
		bool is_set = false;
		for (auto &pair : pairs) {
			if (pair.first != name) {
				result.push_back(std::move(pair));
			} else if (!is_set) {
				result.emplace_back(name, value);
				is_set = true;
			}
		}
		if (!is_set) {
			result.emplace_back(name, value);
		}
		store_pairs(ctx, -1, result);
	}
	update(ctx, -1);
	return 0;
}

static duk_ret_t params_sort(duk_context *ctx)
{
	require_params(ctx);
	{
		url::Pairs pairs = pairs_of(ctx, -1);
		url::sort_form(pairs);
		store_pairs(ctx, -1, pairs);
	}
	update(ctx, -1);
	return 0;
}

static duk_ret_t params_to_string(duk_context *ctx)
{
	require_params(ctx);
	{
		push_text(ctx, url::serialize_form(pairs_of(ctx, -1)));
	}
	return 1;
}

static duk_ret_t params_size(duk_context *ctx)
{
	require_params(ctx);
	duk_get_prop_string(ctx, -1, LIST_MAGIC);
	duk_push_uint(ctx, static_cast<duk_uint_t>(duk_get_length(ctx, -1)));
	return 1;
}

/* forEach(callback, thisArg): the list as it is at each step */
static duk_ret_t params_for_each(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1 || !duk_is_function(ctx, 0)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "URLSearchParams.forEach: a function is needed");
	}
	if (duk_get_top(ctx) < 2) {
		duk_push_undefined(ctx);
	}
	require_params(ctx);
	/* 0 callback, 1 thisArg, 2 this */
	for (duk_uarridx_t i = 0;; i++) {
		duk_get_prop_string(ctx, 2, LIST_MAGIC);
		if (i >= duk_get_length(ctx, -1)) {
			duk_pop(ctx);
			break;
		}
		duk_get_prop_index(ctx, -1, i);
		duk_remove(ctx, -2);
		/* ... pair */
		duk_dup(ctx, 0);
		duk_dup(ctx, 1);
		duk_get_prop_index(ctx, -3, 1);
		duk_get_prop_index(ctx, -4, 0);
		duk_dup(ctx, 2);
		duk_call_method(ctx, 3);
		duk_pop_2(ctx);
	}
	return 0;
}

enum Kind { ENTRIES, KEYS, VALUES };

template <Kind kind>
static duk_ret_t params_iterator(duk_context *ctx)
{
	require_params(ctx);
	duk_push_object(ctx);
	duk_get_global_string(ctx, ITERATOR_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, ITERATED_MAGIC);
	duk_push_uint(ctx, 0);
	duk_put_prop_string(ctx, -2, INDEX_MAGIC);
	duk_push_uint(ctx, kind);
	duk_put_prop_string(ctx, -2, KIND_MAGIC);
	return 1;
}

/* The iterator's next(): over the list as it is now */
static duk_ret_t iterator_next(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, ITERATED_MAGIC);
	if (!duk_is_object(ctx, -1)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a URLSearchParams iterator");
	}
	duk_get_prop_string(ctx, -2, INDEX_MAGIC);
	duk_uarridx_t index = duk_to_uint32(ctx, -1);
	duk_get_prop_string(ctx, -3, KIND_MAGIC);
	auto kind = static_cast<Kind>(duk_to_uint32(ctx, -1));
	duk_pop_2(ctx);
	/* ... this params */
	duk_get_prop_string(ctx, -1, LIST_MAGIC);
	duk_push_object(ctx);
	if (index >= duk_get_length(ctx, -2)) {
		duk_push_undefined(ctx);
		duk_put_prop_string(ctx, -2, "value");
		duk_push_boolean(ctx, true);
		duk_put_prop_string(ctx, -2, "done");
		return 1;
	}
	duk_get_prop_index(ctx, -2, index);
	if (kind == ENTRIES) {
		duk_push_array(ctx);
		duk_get_prop_index(ctx, -2, 0);
		duk_put_prop_index(ctx, -2, 0);
		duk_get_prop_index(ctx, -2, 1);
		duk_put_prop_index(ctx, -2, 1);
	} else {
		duk_get_prop_index(ctx, -1, kind == KEYS ? 0 : 1);
	}
	duk_remove(ctx, -2);
	duk_put_prop_string(ctx, -2, "value");
	duk_push_boolean(ctx, false);
	duk_put_prop_string(ctx, -2, "done");
	duk_push_uint(ctx, index + 1);
	duk_put_prop_string(ctx, -5, INDEX_MAGIC);
	return 1;
}

static duk_ret_t return_this(duk_context *ctx)
{
	duk_push_this(ctx);
	return 1;
}

/* -- Installing ------------------------------------------------------------ */

static void put_method(duk_context *ctx, const char *name, duk_c_function function)
{
	duk_push_c_function(ctx, function, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, name);
}

static void put_accessor(duk_context *ctx, const char *name, duk_c_function getter, duk_c_function setter)
{
	/* ... prototype */
	duk_uint_t flags = DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
		DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE;
	duk_push_string(ctx, name);
	duk_push_c_function(ctx, getter, 0);
	if (setter != nullptr) {
		duk_push_c_function(ctx, setter, 1);
		flags |= DUK_DEFPROP_HAVE_SETTER;
	}
	duk_def_prop(ctx, setter != nullptr ? -4 : -3, flags);
}

/* [Symbol.toStringTag] and [Symbol.iterator] */
static void put_symbol(duk_context *ctx, const char *symbol)
{
	/* ... prototype value */
	duk_get_global_string(ctx, "Symbol");
	duk_get_prop_string(ctx, -1, symbol);
	duk_remove(ctx, -2);
	duk_insert(ctx, -2);
	duk_put_prop(ctx, -3);
}

/* The constructor at the top gets the prototype at the top (left there) */
static void link_prototype(duk_context *ctx)
{
	/* ... constructor prototype */
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, "prototype");
}

}

void dukky_url_install(duk_context *ctx)
{
	using url::Component;

	/* URL */
	duk_push_c_function(ctx, url_api::construct_url, DUK_VARARGS);
	duk_push_c_function(ctx, url_api::parse_url, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "parse");
	duk_push_c_function(ctx, url_api::can_parse_url, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "canParse");
	duk_push_object(ctx);
	url_api::put_accessor(ctx, "href", url_api::get_component<Component::HREF>, url_api::set_href);
	url_api::put_accessor(ctx, "origin", url_api::get_component<Component::ORIGIN>, nullptr);
	url_api::put_accessor(ctx, "protocol", url_api::get_component<Component::PROTOCOL>,
		url_api::set_component<Component::PROTOCOL>);
	url_api::put_accessor(ctx, "username", url_api::get_component<Component::USERNAME>,
		url_api::set_component<Component::USERNAME>);
	url_api::put_accessor(ctx, "password", url_api::get_component<Component::PASSWORD>,
		url_api::set_component<Component::PASSWORD>);
	url_api::put_accessor(ctx, "host", url_api::get_component<Component::HOST>,
		url_api::set_component<Component::HOST>);
	url_api::put_accessor(ctx, "hostname", url_api::get_component<Component::HOSTNAME>,
		url_api::set_component<Component::HOSTNAME>);
	url_api::put_accessor(ctx, "port", url_api::get_component<Component::PORT>,
		url_api::set_component<Component::PORT>);
	url_api::put_accessor(ctx, "pathname", url_api::get_component<Component::PATHNAME>,
		url_api::set_component<Component::PATHNAME>);
	url_api::put_accessor(ctx, "search", url_api::get_component<Component::SEARCH>,
		url_api::set_component<Component::SEARCH>);
	url_api::put_accessor(ctx, "hash", url_api::get_component<Component::HASH>,
		url_api::set_component<Component::HASH>);
	url_api::put_accessor(ctx, "searchParams", url_api::get_search_params, nullptr);
	url_api::put_method(ctx, "toString", url_api::get_component<Component::HREF>);
	url_api::put_method(ctx, "toJSON", url_api::get_component<Component::HREF>);
	url_api::link_prototype(ctx);
	duk_put_global_string(ctx, URL_PROTOTYPE_MAGIC);
	duk_put_global_string(ctx, "URL");

	/* URLSearchParams */
	duk_push_c_function(ctx, url_api::construct_params, DUK_VARARGS);
	duk_push_object(ctx);
	url_api::put_method(ctx, "append", url_api::params_append);
	url_api::put_method(ctx, "delete", url_api::params_delete);
	url_api::put_method(ctx, "get", url_api::params_get);
	url_api::put_method(ctx, "getAll", url_api::params_get_all);
	url_api::put_method(ctx, "has", url_api::params_has);
	url_api::put_method(ctx, "set", url_api::params_set);
	url_api::put_method(ctx, "sort", url_api::params_sort);
	url_api::put_method(ctx, "toString", url_api::params_to_string);
	url_api::put_method(ctx, "forEach", url_api::params_for_each);
	url_api::put_method(ctx, "entries", url_api::params_iterator<url_api::ENTRIES>);
	url_api::put_method(ctx, "keys", url_api::params_iterator<url_api::KEYS>);
	url_api::put_method(ctx, "values", url_api::params_iterator<url_api::VALUES>);
	duk_get_prop_string(ctx, -1, "entries");
	url_api::put_symbol(ctx, "iterator");
	url_api::put_accessor(ctx, "size", url_api::params_size, nullptr);
	duk_push_string(ctx, "URLSearchParams");
	url_api::put_symbol(ctx, "toStringTag");
	url_api::link_prototype(ctx);
	duk_put_global_string(ctx, PARAMS_PROTOTYPE_MAGIC);
	duk_put_global_string(ctx, "URLSearchParams");

	/* the iterators' prototype */
	duk_push_object(ctx);
	url_api::put_method(ctx, "next", url_api::iterator_next);
	duk_push_c_function(ctx, url_api::return_this, 0);
	url_api::put_symbol(ctx, "iterator");
	duk_push_string(ctx, "URLSearchParams Iterator");
	url_api::put_symbol(ctx, "toStringTag");
	duk_put_global_string(ctx, ITERATOR_PROTOTYPE_MAGIC);
}
