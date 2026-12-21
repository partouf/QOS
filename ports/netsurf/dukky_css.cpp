/* NetSurf on QOS: the CSS namespace object: CSS.escape (CSSOM, "serialize
 * an identifier") and CSS.supports, which answers no (libcss doesn't tell
 * what it supports). Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "javascript/duktape/dukky.h"
}

namespace css {

/* Text being made, on the heap; freed with release() (no destructor:
 * Duktape's errors leave frames with longjmp) */
struct Text {
	char *data = nullptr;
	size_t length = 0;
	size_t capacity = 0;
	bool has_failed = false;

	void add(const char *bytes, size_t count)
	{
		if (has_failed) {
			return;
		}
		if (length + count > capacity) {
			size_t next = capacity != 0 ? capacity * 2 : 64;
			while (next < length + count) {
				next *= 2;
			}
			auto grown = static_cast<char *>(realloc(data, next));
			if (grown == nullptr) {
				has_failed = true;
				return;
			}
			data = grown;
			capacity = next;
		}
		memcpy(data + length, bytes, count);
		length += count;
	}

	void release()
	{
		free(data);
		data = nullptr;
	}
};

static bool is_digit(unsigned char c)
{
	return c >= '0' && c <= '9';
}

static bool is_name_character(unsigned char c)
{
	return c >= 0x80 || c == '-' || c == '_' || is_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* CSS.escape(value) */
static duk_ret_t escape(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "CSS.escape: an argument is needed");
	}
	duk_size_t length = 0;
	auto text = reinterpret_cast<const unsigned char *>(duk_to_lstring(ctx, 0, &length));
	Text result;
	for (size_t i = 0; i < length; i++) {
		unsigned char c = text[i];
		char hex[8];
		if (c == 0) {
			result.add("\xEF\xBF\xBD", 3);	/* U+FFFD */
		} else if ((c >= 0x01 && c <= 0x1F) || c == 0x7F || (i == 0 && is_digit(c)) ||
				(i == 1 && is_digit(c) && text[0] == '-')) {
			int count = snprintf(hex, sizeof hex, "\\%x ", c);
			result.add(hex, static_cast<size_t>(count));
		} else if (i == 0 && c == '-' && length == 1) {
			result.add("\\-", 2);
		} else if (is_name_character(c)) {
			/* bytes of UTF-8 sequences (code points from U+0080) too */
			result.add(reinterpret_cast<const char *>(text + i), 1);
		} else {
			result.add("\\", 1);
			result.add(reinterpret_cast<const char *>(text + i), 1);
		}
	}
	if (result.has_failed) {
		result.release();
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	duk_push_lstring(ctx, result.length != 0 ? result.data : "", result.length);
	result.release();
	return 1;
}

/* CSS.supports(property, value) or (condition) */
static duk_ret_t supports(duk_context *ctx)
{
	duk_push_boolean(ctx, false);
	return 1;
}

}

void dukky_css_install(duk_context *ctx)
{
	duk_push_object(ctx);
	duk_push_c_function(ctx, css::escape, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "escape");
	duk_push_c_function(ctx, css::supports, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "supports");
	duk_put_global_string(ctx, "CSS");
}
