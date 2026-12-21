/* NetSurf on QOS: crypto (Web Cryptography's Crypto without subtle):
 * getRandomValues and randomUUID from the system's random numbers (QOS:
 * QKernel's module randomness, through arc4random_buf). Installed by
 * dukky_globals.cpp. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */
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

namespace crypto {

constexpr size_t MAX_BYTES = 65536;

/* Whether the value at idx is an instance of the global constructor name */
static bool is_instance(duk_context *ctx, duk_idx_t idx, const char *name)
{
	bool is_it = false;
	if (duk_get_global_string(ctx, name) && duk_is_function(ctx, -1)) {
		is_it = duk_instanceof(ctx, idx, -1);
	}
	duk_pop(ctx);
	return is_it;
}

/* crypto.getRandomValues(array): an integer typed array filled; the array */
static duk_ret_t get_random_values(duk_context *ctx)
{
	duk_size_t length = 0;
	void *bytes = duk_get_top(ctx) >= 1 ? duk_get_buffer_data(ctx, 0, &length) : nullptr;
	if (bytes == nullptr || is_instance(ctx, 0, "ArrayBuffer") || is_instance(ctx, 0, "DataView") ||
			is_instance(ctx, 0, "Float32Array") || is_instance(ctx, 0, "Float64Array") ||
			is_instance(ctx, 0, "Float16Array")) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "getRandomValues: an integer typed array is needed");
	}
	if (length > MAX_BYTES) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "getRandomValues: at most 65536 bytes");
	}
	arc4random_buf(bytes, length);
	duk_dup(ctx, 0);
	return 1;
}

/* crypto.randomUUID(): a version 4 UUID */
static duk_ret_t random_uuid(duk_context *ctx)
{
	uint8_t bytes[16];
	char text[37];
	arc4random_buf(bytes, sizeof bytes);
	bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40);
	bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80);
	char *at = text;
	for (size_t i = 0; i < sizeof bytes; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10) {
			*at++ = '-';
		}
		at += snprintf(at, 3, "%02x", bytes[i]);
	}
	duk_push_lstring(ctx, text, 36);
	return 1;
}

static duk_ret_t illegal_constructor(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Illegal constructor");
}

}

/* Crypto, its prototype, and crypto, an instance of it */
void dukky_crypto_install(duk_context *ctx)
{
	duk_push_c_function(ctx, crypto::illegal_constructor, 0);
	duk_push_object(ctx);
	duk_push_c_function(ctx, crypto::get_random_values, 1);
	duk_put_prop_string(ctx, -2, "getRandomValues");
	duk_push_c_function(ctx, crypto::random_uuid, 0);
	duk_put_prop_string(ctx, -2, "randomUUID");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	/* ... Crypto prototype */
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, "prototype");
	duk_push_object(ctx);
	duk_insert(ctx, -2);
	duk_set_prototype(ctx, -2);
	/* ... Crypto crypto */
	duk_put_global_string(ctx, "crypto");
	duk_put_global_string(ctx, "Crypto");
}
