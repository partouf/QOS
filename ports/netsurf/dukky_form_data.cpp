/* NetSurf on QOS: FormData (XHR Standard): an ordered list of name and
 * value entries, kept on the object (values are strings: there is no Blob
 * or File here), and its multipart/form-data encoding for
 * XMLHttpRequest.send. new FormData(form) isn't supported (a TypeError).
 * Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "javascript/duktape/dukky.h"
}

/* On a FormData: its entries, an array of [name, value] */
#define ENTRIES_MAGIC MAGIC(FORM_DATA_ENTRIES)
/* On the global object: FormData's prototype */
#define PROTOTYPE_MAGIC MAGIC(FORM_DATA_PROTOTYPE)

namespace form_data {

/* Pushes this FormData's entries (a TypeError on another object) */
static void push_entries(duk_context *ctx)
{
	duk_push_this(ctx);
	if (!duk_is_object(ctx, -1)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a FormData");
	}
	duk_get_prop_string(ctx, -1, ENTRIES_MAGIC);
	if (!duk_is_object(ctx, -1)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a FormData");
	}
	duk_remove(ctx, -2);
}

static void push_pair(duk_context *ctx, duk_idx_t name_idx, duk_idx_t value_idx)
{
	duk_push_array(ctx);
	duk_dup(ctx, name_idx);
	duk_to_string(ctx, -1);
	duk_put_prop_index(ctx, -2, 0);
	duk_dup(ctx, value_idx);
	duk_to_string(ctx, -1);
	duk_put_prop_index(ctx, -2, 1);
}

/* Whether the entry at index of the entries array (top) is named like the
 * string at name_idx */
static bool is_named(duk_context *ctx, duk_uarridx_t index, duk_idx_t name_idx)
{
	duk_get_prop_index(ctx, -1, index);
	duk_get_prop_index(ctx, -1, 0);
	bool same = duk_strict_equals(ctx, -1, name_idx);
	duk_pop_2(ctx);
	return same;
}

static duk_ret_t construct(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "FormData: use new");
	}
	if (duk_get_top(ctx) > 0 && !duk_is_undefined(ctx, 0)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "FormData: a form isn't supported here");
	}
	duk_push_object(ctx);
	duk_get_global_string(ctx, PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_push_array(ctx);
	duk_put_prop_string(ctx, -2, ENTRIES_MAGIC);
	return 1;
}

static duk_ret_t append(duk_context *ctx)
{
	if (duk_get_top(ctx) < 2) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "append: 2 arguments required");
	}
	push_entries(ctx);
	push_pair(ctx, 0, 1);
	duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(duk_get_length(ctx, -2)));
	return 0;
}

/* delete(name), and set's removal: every entry named name goes */
static void remove_named(duk_context *ctx, duk_idx_t name_idx)
{
	push_entries(ctx);
	duk_push_array(ctx);
	duk_size_t length = duk_get_length(ctx, -2);
	duk_uarridx_t kept = 0;
	for (duk_uarridx_t i = 0; i < length; i++) {
		duk_dup(ctx, -2);
		bool named = is_named(ctx, i, name_idx);
		duk_pop(ctx);
		if (!named) {
			duk_get_prop_index(ctx, -2, i);
			duk_put_prop_index(ctx, -2, kept++);
		}
	}
	duk_push_this(ctx);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, ENTRIES_MAGIC);
	duk_pop_3(ctx);
}

static duk_ret_t delete_entries(duk_context *ctx)
{
	duk_to_string(ctx, 0);
	remove_named(ctx, 0);
	return 0;
}

/* get(name): the first value, or null; getAll(name): all of them */
static duk_ret_t get_values(duk_context *ctx, bool all)
{
	duk_to_string(ctx, 0);
	push_entries(ctx);
	if (all) {
		duk_push_array(ctx);
	}
	duk_size_t length = duk_get_length(ctx, all ? -2 : -1);
	duk_uarridx_t found = 0;
	for (duk_uarridx_t i = 0; i < length; i++) {
		if (all) {
			duk_dup(ctx, -2);
		}
		bool named = is_named(ctx, i, 0);
		if (named) {
			duk_get_prop_index(ctx, -1, i);
			duk_get_prop_index(ctx, -1, 1);
			duk_remove(ctx, -2);
			if (!all) {
				return 1;
			}
			duk_remove(ctx, -2);
			duk_put_prop_index(ctx, -2, found++);
			continue;
		}
		if (all) {
			duk_pop(ctx);
		}
	}
	if (!all) {
		duk_push_null(ctx);
	}
	return 1;
}

static duk_ret_t get(duk_context *ctx) { return get_values(ctx, false); }
static duk_ret_t get_all(duk_context *ctx) { return get_values(ctx, true); }

static duk_ret_t has(duk_context *ctx)
{
	duk_to_string(ctx, 0);
	push_entries(ctx);
	duk_size_t length = duk_get_length(ctx, -1);
	for (duk_uarridx_t i = 0; i < length; i++) {
		if (is_named(ctx, i, 0)) {
			duk_push_boolean(ctx, true);
			return 1;
		}
	}
	duk_push_boolean(ctx, false);
	return 1;
}

/* set(name, value): in place of the first entry named name (the others
 * go), or at the end */
static duk_ret_t set(duk_context *ctx)
{
	if (duk_get_top(ctx) < 2) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "set: 2 arguments required");
	}
	duk_to_string(ctx, 0);
	push_entries(ctx);
	duk_size_t length = duk_get_length(ctx, -1);
	for (duk_uarridx_t i = 0; i < length; i++) {
		if (is_named(ctx, i, 0)) {
			/* the first one gets the value, the rest go */
			push_pair(ctx, 0, 1);
			duk_put_prop_index(ctx, -2, i);
			duk_push_array(ctx);
			duk_uarridx_t kept = 0;
			for (duk_uarridx_t k = 0; k < length; k++) {
				if (k > i) {
					duk_dup(ctx, -2);
					bool named = is_named(ctx, k, 0);
					duk_pop(ctx);
					if (named) {
						continue;
					}
				}
				duk_get_prop_index(ctx, -2, k);
				duk_put_prop_index(ctx, -2, kept++);
			}
			duk_push_this(ctx);
			duk_dup(ctx, -2);
			duk_put_prop_string(ctx, -2, ENTRIES_MAGIC);
			return 0;
		}
	}
	push_pair(ctx, 0, 1);
	duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(length));
	return 0;
}

/* entries(), keys(), values(): iterators over a copy, through the entries
 * array's own iterator */
static duk_ret_t iterate(duk_context *ctx, int which)
{
	push_entries(ctx);
	duk_push_array(ctx);
	duk_size_t length = duk_get_length(ctx, -2);
	for (duk_uarridx_t i = 0; i < length; i++) {
		duk_get_prop_index(ctx, -2, i);
		if (which == 0) {
			/* a copy of the pair */
			duk_push_array(ctx);
			duk_get_prop_index(ctx, -2, 0);
			duk_put_prop_index(ctx, -2, 0);
			duk_get_prop_index(ctx, -2, 1);
			duk_put_prop_index(ctx, -2, 1);
			duk_remove(ctx, -2);
		} else {
			duk_get_prop_index(ctx, -1, which == 1 ? 0 : 1);
			duk_remove(ctx, -2);
		}
		duk_put_prop_index(ctx, -2, i);
	}
	duk_get_prop_string(ctx, -1, "values");
	duk_dup(ctx, -2);
	duk_call_method(ctx, 0);
	return 1;
}

static duk_ret_t entries(duk_context *ctx) { return iterate(ctx, 0); }
static duk_ret_t keys(duk_context *ctx) { return iterate(ctx, 1); }
static duk_ret_t values(duk_context *ctx) { return iterate(ctx, 2); }

/* forEach(callback, thisArg): callback(value, name, formData) */
static duk_ret_t for_each(duk_context *ctx)
{
	if (!duk_is_function(ctx, 0)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "forEach: parameter 1 is not a function");
	}
	if (duk_get_top(ctx) < 2) {
		duk_push_undefined(ctx);
	}
	duk_set_top(ctx, 2);
	push_entries(ctx);
	duk_size_t length = duk_get_length(ctx, -1);
	for (duk_uarridx_t i = 0; i < length; i++) {
		duk_dup(ctx, 0);
		duk_dup(ctx, 1);
		duk_get_prop_index(ctx, 2, i);
		duk_get_prop_index(ctx, -1, 1);
		duk_get_prop_index(ctx, -2, 0);
		duk_remove(ctx, -3);
		duk_push_this(ctx);
		duk_call_method(ctx, 3);
		duk_pop(ctx);
	}
	return 0;
}

}

/* Whether the value at idx is a FormData */
bool dukky_is_form_data(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_object(ctx, idx)) {
		return false;
	}
	duk_get_prop_string(ctx, idx, ENTRIES_MAGIC);
	bool is = duk_is_object(ctx, -1);
	duk_pop(ctx);
	return is;
}

/* The FormData at idx as multipart/form-data with boundary (malloc'ed, NUL
 * terminated), or NULL */
char *dukky_form_data_multipart(duk_context *ctx, duk_idx_t idx, const char *boundary, size_t *length)
{
	idx = duk_normalize_index(ctx, idx);
	duk_get_prop_string(ctx, idx, ENTRIES_MAGIC);
	size_t capacity = 256;
	size_t used = 0;
	char *out = static_cast<char *>(malloc(capacity));
	bool failed = out == nullptr;
	auto add = [&](const char *text, size_t count) {
		if (failed) {
			return;
		}
		if (used + count + 1 > capacity) {
			size_t grown = capacity * 2 > used + count + 1 ? capacity * 2 : used + count + 1;
			auto *bigger = static_cast<char *>(realloc(out, grown));
			if (bigger == nullptr) {
				failed = true;
				return;
			}
			out = bigger;
			capacity = grown;
		}
		memcpy(out + used, text, count);
		used += count;
		out[used] = '\0';
	};
	auto add_text = [&](const char *text) { add(text, strlen(text)); };
	/* a name in a header: quotes, CR and LF escaped (HTML's encoding) */
	auto add_name = [&](const char *name, size_t name_length) {
		for (size_t i = 0; i < name_length; i++) {
			switch (name[i]) {
			case '"': add_text("%22"); break;
			case '\r': add_text("%0D"); break;
			case '\n': add_text("%0A"); break;
			default: add(name + i, 1); break;
			}
		}
	};
	duk_size_t count = duk_get_length(ctx, -1);
	for (duk_uarridx_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, -1, i);
		duk_size_t name_length = 0, value_length = 0;
		duk_get_prop_index(ctx, -1, 0);
		const char *name = duk_get_lstring(ctx, -1, &name_length);
		duk_get_prop_index(ctx, -2, 1);
		const char *value = duk_get_lstring(ctx, -1, &value_length);
		add_text("--");
		add_text(boundary);
		add_text("\r\nContent-Disposition: form-data; name=\"");
		add_name(name != nullptr ? name : "", name_length);
		add_text("\"\r\n\r\n");
		add(value != nullptr ? value : "", value_length);
		add_text("\r\n");
		duk_pop_3(ctx);
	}
	add_text("--");
	add_text(boundary);
	add_text("--\r\n");
	duk_pop(ctx);
	if (failed) {
		free(out);
		return nullptr;
	}
	*length = used;
	return out;
}

/* FormData, on the global object */
void dukky_form_data_install(duk_context *ctx)
{
	using namespace form_data;
	duk_push_c_function(ctx, construct, DUK_VARARGS);
	duk_push_object(ctx);
	static const struct {
		const char *name;
		duk_c_function function;
		duk_idx_t count;
	} methods[] = {
		{"append", append, DUK_VARARGS},
		{"delete", delete_entries, 1},
		{"get", get, 1},
		{"getAll", get_all, 1},
		{"has", has, 1},
		{"set", set, DUK_VARARGS},
		{"entries", entries, 0},
		{"keys", keys, 0},
		{"values", values, 0},
		{"forEach", for_each, DUK_VARARGS},
	};
	for (const auto &method : methods) {
		duk_push_c_function(ctx, method.function, method.count);
		duk_put_prop_string(ctx, -2, method.name);
	}
	/* [Symbol.iterator] is entries */
	duk_get_global_string(ctx, "Symbol");
	duk_get_prop_string(ctx, -1, "iterator");
	duk_remove(ctx, -2);
	duk_get_prop_string(ctx, -2, "entries");
	duk_put_prop(ctx, -3);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, PROTOTYPE_MAGIC);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "FormData");
}
