/* NetSurf on QOS: customElements, HTML's CustomElementRegistry: the
 * registry only. NetSurf's DOM doesn't upgrade elements to the classes
 * defined here, so custom elements stay plain ones (upgrade() does
 * nothing). Installed by dukky_globals.cpp. Copied to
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

/* On the registry: [name, constructor] of each definition */
#define DEFINITIONS_MAGIC MAGIC(CUSTOM_ELEMENT_DEFINITIONS)
/* On the registry: [name, promise, resolve] of each whenDefined() waiting */
#define WAITING_MAGIC MAGIC(CUSTOM_ELEMENT_WAITING)

namespace custom_elements {

/* The next code point of UTF-8 text at at (advanced) */
static uint32_t next_code_point(const unsigned char *text, size_t length, size_t &at)
{
	unsigned char c = text[at++];
	size_t more = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
	uint32_t code = more == 0 ? c : more == 1 ? (c & 0x1F) : more == 2 ? (c & 0x0F) : (c & 0x07);
	for (size_t i = 0; i < more && at < length; i++) {
		code = (code << 6) | (text[at++] & 0x3F);
	}
	return code;
}

/* HTML's PCENChar */
static bool is_name_character(uint32_t c)
{
	return c == '-' || c == '.' || (c >= '0' && c <= '9') || c == '_' || (c >= 'a' && c <= 'z') || c == 0xB7 ||
		(c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x37D) ||
		(c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) || (c >= 0x203F && c <= 0x2040) ||
		(c >= 0x2070 && c <= 0x218F) || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) ||
		(c >= 0xF900 && c <= 0xFDCF) || (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}

/* HTML's "valid custom element name" */
static bool is_valid_name(const char *name, size_t length)
{
	static const char *const reserved[] = {
		"annotation-xml", "color-profile", "font-face", "font-face-src",
		"font-face-uri", "font-face-format", "font-face-name", "missing-glyph",
	};
	auto text = reinterpret_cast<const unsigned char *>(name);
	if (length == 0 || text[0] < 'a' || text[0] > 'z') {
		return false;
	}
	bool has_hyphen = false;
	for (size_t at = 0; at < length;) {
		uint32_t code = next_code_point(text, length, at);
		if (!is_name_character(code)) {
			return false;
		}
		has_hyphen = has_hyphen || code == '-';
	}
	if (!has_hyphen) {
		return false;
	}
	for (const char *word : reserved) {
		if (strlen(word) == length && memcmp(word, name, length) == 0) {
			return false;
		}
	}
	return true;
}

/* The registry's (this) array under key, made when it isn't there */
static void push_state(duk_context *ctx, const char *key)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, key);
	if (!duk_is_object(ctx, -1)) {
		duk_pop(ctx);
		duk_push_array(ctx);
		duk_dup(ctx, -1);
		duk_put_prop_string(ctx, -3, key);
	}
	duk_remove(ctx, -2);
}

/* The index of the entry of the array on top whose element at field is
 * strictly equal to the value at idx; -1 if none is */
static int find(duk_context *ctx, duk_idx_t idx, duk_uarridx_t field)
{
	idx = duk_normalize_index(ctx, idx);
	duk_size_t count = duk_get_length(ctx, -1);
	for (duk_size_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(i));
		bool is_it = false;
		if (duk_is_object(ctx, -1)) {
			duk_get_prop_index(ctx, -1, field);
			is_it = duk_strict_equals(ctx, -1, idx);
			duk_pop(ctx);
		}
		duk_pop(ctx);
		if (is_it) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

/* The name argument at idx as a string, in its place; its text */
static const char *name_argument(duk_context *ctx, duk_idx_t idx, duk_size_t *length)
{
	return duk_to_lstring(ctx, idx, length);
}

/* define(name, constructor, options) */
static duk_ret_t define(duk_context *ctx)
{
	duk_size_t length = 0;
	if (duk_get_top(ctx) < 2 || !duk_is_function(ctx, 1)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "customElements.define: the constructor isn't one");
	}
	const char *name = name_argument(ctx, 0, &length);
	if (!is_valid_name(name, length)) {
		return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' is not a valid custom element name", name);
	}
	push_state(ctx, DEFINITIONS_MAGIC);
	if (find(ctx, 0, 0) >= 0) {
		return duk_error(ctx, DUK_ERR_ERROR, "NotSupportedError: '%s' has already been defined as a custom element",
			name);
	}
	if (find(ctx, 1, 1) >= 0) {
		return duk_error(ctx, DUK_ERR_ERROR, "NotSupportedError: this constructor has already been defined");
	}
	duk_push_array(ctx);
	duk_dup(ctx, 0);
	duk_put_prop_index(ctx, -2, 0);
	duk_dup(ctx, 1);
	duk_put_prop_index(ctx, -2, 1);
	duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(duk_get_length(ctx, -2)));
	duk_pop(ctx);
	/* whenDefined(name)'s promise is resolved with the constructor */
	push_state(ctx, WAITING_MAGIC);
	int waiting = find(ctx, 0, 0);
	if (waiting >= 0) {
		duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(waiting));
		duk_get_prop_index(ctx, -1, 2);
		duk_dup(ctx, 1);
		duk_call(ctx, 1);
		duk_pop_2(ctx);
		/* the entry is done with */
		duk_push_undefined(ctx);
		duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(waiting));
	}
	duk_pop(ctx);
	return 0;
}

/* get(name): the constructor, or undefined */
static duk_ret_t get(duk_context *ctx)
{
	duk_size_t length = 0;
	if (duk_get_top(ctx) < 1) {
		duk_push_undefined(ctx);
	}
	name_argument(ctx, 0, &length);
	push_state(ctx, DEFINITIONS_MAGIC);
	int found = find(ctx, 0, 0);
	if (found < 0) {
		duk_push_undefined(ctx);
		return 1;
	}
	duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(found));
	duk_get_prop_index(ctx, -1, 1);
	return 1;
}

/* getName(constructor): the name, or null */
static duk_ret_t get_name(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		duk_push_undefined(ctx);
	}
	push_state(ctx, DEFINITIONS_MAGIC);
	int found = find(ctx, 0, 1);
	if (found < 0) {
		duk_push_null(ctx);
		return 1;
	}
	duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(found));
	duk_get_prop_index(ctx, -1, 0);
	return 1;
}

/* whenDefined(name): a promise of the constructor */
static duk_ret_t when_defined(duk_context *ctx)
{
	duk_size_t length = 0;
	if (duk_get_top(ctx) < 1) {
		duk_push_undefined(ctx);
	}
	const char *name = name_argument(ctx, 0, &length);
	if (!is_valid_name(name, length)) {
		duk_push_promise(ctx);
		duk_push_error_object(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' is not a valid custom element name",
			name);
		duk_call(ctx, 1);
		duk_pop_2(ctx);
		return 1;
	}
	push_state(ctx, DEFINITIONS_MAGIC);
	int defined = find(ctx, 0, 0);
	if (defined >= 0) {
		duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(defined));
		duk_get_prop_index(ctx, -1, 1);
		/* ... definitions entry constructor */
		duk_push_promise(ctx);
		duk_pop(ctx);
		duk_dup(ctx, -3);
		duk_call(ctx, 1);
		duk_pop_2(ctx);
		return 1;
	}
	duk_pop(ctx);
	push_state(ctx, WAITING_MAGIC);
	int waiting = find(ctx, 0, 0);
	if (waiting >= 0) {
		duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(waiting));
		duk_get_prop_index(ctx, -1, 1);
		return 1;
	}
	/* ... waiting */
	duk_push_promise(ctx);
	duk_pop(ctx);
	/* ... waiting promise resolve */
	duk_push_array(ctx);
	duk_dup(ctx, 0);
	duk_put_prop_index(ctx, -2, 0);
	duk_dup(ctx, -3);
	duk_put_prop_index(ctx, -2, 1);
	duk_dup(ctx, -2);
	duk_put_prop_index(ctx, -2, 2);
	duk_put_prop_index(ctx, -4, static_cast<duk_uarridx_t>(duk_get_length(ctx, -4)));
	duk_pop(ctx);
	return 1;
}

/* upgrade(root): NetSurf's DOM doesn't upgrade elements */
static duk_ret_t upgrade(duk_context *ctx)
{
	return 0;
}

static duk_ret_t illegal_constructor(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Illegal constructor");
}

}

/* CustomElementRegistry, its prototype, and customElements */
void dukky_custom_elements_install(duk_context *ctx)
{
	static const struct {
		const char *name;
		duk_c_function function;
		duk_idx_t count;
	} methods[] = {
		{"define", custom_elements::define, DUK_VARARGS},
		{"get", custom_elements::get, DUK_VARARGS},
		{"getName", custom_elements::get_name, DUK_VARARGS},
		{"whenDefined", custom_elements::when_defined, DUK_VARARGS},
		{"upgrade", custom_elements::upgrade, DUK_VARARGS},
	};
	duk_push_c_function(ctx, custom_elements::illegal_constructor, 0);
	duk_push_object(ctx);
	for (const auto &method : methods) {
		duk_push_c_function(ctx, method.function, method.count);
		duk_put_prop_string(ctx, -2, method.name);
	}
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, "prototype");
	duk_push_object(ctx);
	duk_insert(ctx, -2);
	duk_set_prototype(ctx, -2);
	/* ... CustomElementRegistry customElements */
	duk_put_global_string(ctx, "customElements");
	duk_put_global_string(ctx, "CustomElementRegistry");
}
