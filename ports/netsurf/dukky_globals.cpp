/* NetSurf on QOS: the objects of a page's global object that aren't WebIDL
 * interfaces (NetSurf's bindings make those), installed before
 * polyfill.js runs. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "javascript/duktape/dukky.h"
#include "desktop/qos_js_console.h"
}

/* __qosConsoleReply(text): the remote JavaScript console's answer
 * (desktop/qos_js_console.h) */
static duk_ret_t console_reply(duk_context *ctx)
{
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	qos_js_console_reply(text, length);
	return 0;
}

/* requestAnimationFrame: the callback about a frame (16 ms) later,
 * through the window's setTimeout, with the time then (Date.now()); the
 * tick has the callback as its this (bound) */
static duk_ret_t animation_frame_tick(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_global_string(ctx, "Date");
	duk_get_prop_string(ctx, -1, "now");
	duk_dup(ctx, -2);
	duk_call_method(ctx, 0);
	duk_remove(ctx, -2);
	duk_call(ctx, 1);
	return 0;
}

static duk_ret_t request_animation_frame(duk_context *ctx)
{
	if (!duk_is_function(ctx, 0)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR,
			"requestAnimationFrame: parameter 1 is not a function");
	}
	duk_get_global_string(ctx, "setTimeout");
	duk_push_c_function(ctx, animation_frame_tick, 0);
	duk_get_prop_string(ctx, -1, "bind");
	duk_dup(ctx, -2);
	duk_dup(ctx, 0);
	duk_call_method(ctx, 1);
	duk_remove(ctx, -2);
	duk_push_int(ctx, 16);
	duk_call(ctx, 2);
	return 1;
}

static duk_ret_t cancel_animation_frame(duk_context *ctx)
{
	duk_get_global_string(ctx, "clearTimeout");
	duk_dup(ctx, 0);
	duk_call(ctx, 1);
	return 0;
}

void dukky_animation_frames_install(duk_context *ctx)
{
	duk_push_c_function(ctx, request_animation_frame, 1);
	duk_put_global_string(ctx, "requestAnimationFrame");
	duk_push_c_function(ctx, cancel_animation_frame, 1);
	duk_put_global_string(ctx, "cancelAnimationFrame");
}

void dukky_qos_globals(duk_context *ctx)
{
	duk_push_c_function(ctx, console_reply, 1);
	duk_put_global_string(ctx, "__qosConsoleReply");
	dukky_dom_exception_install(ctx);
	dukky_intl_install(ctx);
	dukky_animation_frames_install(ctx);
	dukky_geometry_install(ctx);
	dukky_range_install(ctx);
	dukky_canvas_install(ctx);
	dukky_form_data_install(ctx);
	dukky_abort_install(ctx);
	dukky_computed_style_install(ctx);
	dukky_css_install(ctx);
	dukky_crypto_install(ctx);
	dukky_custom_elements_install(ctx);
	dukky_media_install(ctx);
	dukky_url_install(ctx);
}
