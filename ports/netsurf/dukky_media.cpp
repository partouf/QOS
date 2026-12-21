/* NetSurf on QOS: matchMedia and MediaQueryList (CSSOM View), matched by
 * libcss as the page's style sheets are (css_select_media_query_matches,
 * libcss.patch) against the page's media (screen) with the viewport's size
 * as it is when matches is read; change events aren't fired, the listener
 * methods keep nothing. Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "html/private.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

/* On a MediaQueryList: its media query list's text */
#define MEDIA_MAGIC MAGIC(MEDIA_QUERY_LIST)
/* On the global object: MediaQueryList's prototype */
#define PROTOTYPE_MAGIC MAGIC(MEDIA_QUERY_LIST_PROTOTYPE)

namespace media {

/* The page of the global object, or NULL */
static struct html_content *page_of(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto window = static_cast<window_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	return window != nullptr ? window->htmlc : nullptr;
}

/* MediaQueryList.prototype.media */
static duk_ret_t get_media(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, MEDIA_MAGIC);
	if (!duk_is_string(ctx, -1)) {
		duk_pop(ctx);
		duk_push_string(ctx, "");
	}
	return 1;
}

/* MediaQueryList.prototype.matches: now, for the page's media */
static duk_ret_t get_matches(duk_context *ctx)
{
	duk_size_t length = 0;
	bool matches = false;
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, MEDIA_MAGIC);
	const char *query = duk_get_lstring(ctx, -1, &length);
	struct html_content *page = page_of(ctx);
	if (query != nullptr && page != nullptr) {
		/* the viewport's size now (scripts run before NetSurf asks) */
		html_get_dimensions(page);
		if (css_select_media_query_matches(&page->unit_len_ctx, &page->media,
				reinterpret_cast<const uint8_t *>(query), length, &matches) != CSS_OK) {
			matches = false;
		}
	}
	duk_push_boolean(ctx, matches);
	return 1;
}

/* addListener, removeListener, addEventListener, removeEventListener */
static duk_ret_t keep_nothing(duk_context *ctx)
{
	return 0;
}

static duk_ret_t dispatch_event(duk_context *ctx)
{
	duk_push_boolean(ctx, true);
	return 1;
}

/* matchMedia(query) */
static duk_ret_t match_media(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "matchMedia: a query is needed");
	}
	duk_to_lstring(ctx, 0, nullptr);
	duk_push_object(ctx);
	duk_get_global_string(ctx, PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, 0);
	duk_put_prop_string(ctx, -2, MEDIA_MAGIC);
	duk_push_null(ctx);
	duk_put_prop_string(ctx, -2, "onchange");
	return 1;
}

static duk_ret_t illegal_constructor(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Illegal constructor");
}

static void define_getter(duk_context *ctx, const char *name, duk_c_function getter)
{
	/* ... prototype */
	duk_push_string(ctx, name);
	duk_push_c_function(ctx, getter, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
		DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

}

/* MediaQueryList, its prototype, and matchMedia */
void dukky_media_install(duk_context *ctx)
{
	duk_push_c_function(ctx, media::illegal_constructor, 0);
	duk_push_object(ctx);
	media::define_getter(ctx, "media", media::get_media);
	media::define_getter(ctx, "matches", media::get_matches);
	for (const char *name : {"addListener", "removeListener", "addEventListener", "removeEventListener"}) {
		duk_push_c_function(ctx, media::keep_nothing, DUK_VARARGS);
		duk_put_prop_string(ctx, -2, name);
	}
	duk_push_c_function(ctx, media::dispatch_event, 1);
	duk_put_prop_string(ctx, -2, "dispatchEvent");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, PROTOTYPE_MAGIC);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "MediaQueryList");
	duk_push_c_function(ctx, media::match_media, DUK_VARARGS);
	duk_put_global_string(ctx, "matchMedia");
}
