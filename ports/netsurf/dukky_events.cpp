/* NetSurf on QOS: new Event(type, init) and new CustomEvent(type, init)
 * (DOM Standard; NetSurf's events couldn't be constructed), CustomEvent's
 * detail (kept on the event's object) and initCustomEvent. The
 * constructors are in dukky_inject_not_ctr's table (dukky.c), the rest in
 * CustomEvent.bnd. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "javascript/duktape/dukky.h"
}

/* On a CustomEvent: its detail */
#define DETAIL_MAGIC MAGIC(CUSTOM_EVENT_DETAIL)

namespace events {

/* The init dictionary's boolean member name (false if absent) */
static bool init_flag(duk_context *ctx, duk_idx_t init_idx, const char *name)
{
	if (!duk_is_object(ctx, init_idx)) {
		return false;
	}
	duk_get_prop_string(ctx, init_idx, name);
	bool value = duk_to_boolean(ctx, -1);
	duk_pop(ctx);
	return value;
}

/* Pushes a new event: type at 0, the init dictionary at 1 */
static void push_event(duk_context *ctx, const char *interface_name)
{
	if (!duk_is_constructor_call(ctx)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "%s: use new", interface_name);
	}
	if (duk_get_top(ctx) < 1) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "%s: 1 argument required", interface_name);
	}
	if (duk_get_top(ctx) < 2) {
		duk_push_undefined(ctx);
	}
	duk_size_t length = 0;
	const char *type = duk_to_lstring(ctx, 0, &length);
	dom_string *type_string = nullptr;
	dom_event *event = nullptr;
	if (dom_string_create(reinterpret_cast<const uint8_t *>(type), length, &type_string) != DOM_NO_ERR) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	if (dom_event_create(&event) != DOM_NO_ERR) {
		dom_string_unref(type_string);
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dom_exception err = dom_event_init(event, type_string, init_flag(ctx, 1, "bubbles"),
		init_flag(ctx, 1, "cancelable"));
	dom_string_unref(type_string);
	if (err != DOM_NO_ERR) {
		dom_event_unref(event);
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dukky_push_event(ctx, event);
	dom_event_unref(event);
}

}

duk_ret_t dukky_event_constructor(duk_context *ctx)
{
	events::push_event(ctx, "Event");
	return 1;
}

duk_ret_t dukky_custom_event_constructor(duk_context *ctx)
{
	events::push_event(ctx, "CustomEvent");
	duk_get_global_string(ctx, "CustomEvent");
	duk_get_prop_string(ctx, -1, "prototype");
	duk_remove(ctx, -2);
	duk_set_prototype(ctx, -2);
	if (duk_is_object(ctx, 1)) {
		duk_get_prop_string(ctx, 1, "detail");
	} else {
		duk_push_undefined(ctx);
	}
	if (duk_is_undefined(ctx, -1)) {
		duk_pop(ctx);
		duk_push_null(ctx);
	}
	duk_put_prop_string(ctx, -2, DETAIL_MAGIC);
	return 1;
}

/* CustomEvent.detail */
duk_ret_t dukky_custom_event_detail(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, DETAIL_MAGIC);
	if (duk_is_undefined(ctx, -1)) {
		duk_pop(ctx);
		duk_push_null(ctx);
	}
	return 1;
}

/* initCustomEvent(type, bubbles, cancelable, detail) on the event (dom) */
duk_ret_t dukky_custom_event_init(duk_context *ctx, struct dom_event *event)
{
	duk_size_t length = 0;
	const char *type = duk_to_lstring(ctx, 0, &length);
	dom_string *type_string = nullptr;
	if (dom_string_create(reinterpret_cast<const uint8_t *>(type), length, &type_string) != DOM_NO_ERR) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dom_event_init(event, type_string, duk_to_boolean(ctx, 1), duk_to_boolean(ctx, 2));
	dom_string_unref(type_string);
	duk_push_this(ctx);
	if (duk_get_top(ctx) > 4 && !duk_is_undefined(ctx, 3)) {
		duk_dup(ctx, 3);
	} else {
		duk_push_null(ctx);
	}
	duk_put_prop_string(ctx, -2, DETAIL_MAGIC);
	return 0;
}
