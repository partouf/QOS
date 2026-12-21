/* NetSurf on QOS: AbortController and AbortSignal (DOM Standard). A signal
 * is one of NetSurf's EventTargets (its listeners kept on it) with
 * AbortSignal.prototype; aborting sets aborted and reason and fires abort
 * at it (onabort, then the listeners: dukky_fire_object_event). An abort
 * without a reason gets an AbortError, AbortSignal.timeout a TimeoutError
 * (Errors with those names: there is no DOMException here). Installed by
 * dukky_globals.cpp. Copied to content/handlers/javascript/duktape by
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

/* On a signal: aborted, reason */
#define ABORTED_MAGIC MAGIC(ABORT_SIGNAL_ABORTED)
#define REASON_MAGIC MAGIC(ABORT_SIGNAL_REASON)
/* On a controller: its signal */
#define SIGNAL_MAGIC MAGIC(ABORT_CONTROLLER_SIGNAL)
/* On the global object: the prototypes */
#define SIGNAL_PROTOTYPE_MAGIC MAGIC(ABORT_SIGNAL_PROTOTYPE)
#define CONTROLLER_PROTOTYPE_MAGIC MAGIC(ABORT_CONTROLLER_PROTOTYPE)

namespace abort_signal {

static duk_ret_t illegal_constructor(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Illegal constructor");
}

/* Pushes a new signal, not aborted */
static void push_signal(duk_context *ctx)
{
	if (dukky_create_object(ctx, PROTO_NAME(EVENTTARGET), 0) != DUK_EXEC_SUCCESS) {
		duk_error(ctx, DUK_ERR_ERROR, "the signal couldn't be made");
	}
	duk_get_global_string(ctx, SIGNAL_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_push_boolean(ctx, false);
	duk_put_prop_string(ctx, -2, ABORTED_MAGIC);
}

/* Pushes an Error named name */
static void push_named_error(duk_context *ctx, const char *name, const char *message)
{
	duk_push_error_object(ctx, DUK_ERR_ERROR, "%s", message);
	duk_push_string(ctx, name);
	duk_put_prop_string(ctx, -2, "name");
}

/* Aborts the signal at idx with the reason at reason_idx (undefined: an
 * AbortError), unless it is aborted already */
static void abort_signal(duk_context *ctx, duk_idx_t idx, duk_idx_t reason_idx)
{
	idx = duk_normalize_index(ctx, idx);
	reason_idx = duk_normalize_index(ctx, reason_idx);
	duk_get_prop_string(ctx, idx, ABORTED_MAGIC);
	bool aborted = duk_to_boolean(ctx, -1);
	duk_pop(ctx);
	if (aborted) {
		return;
	}
	duk_push_boolean(ctx, true);
	duk_put_prop_string(ctx, idx, ABORTED_MAGIC);
	if (duk_is_undefined(ctx, reason_idx)) {
		push_named_error(ctx, "AbortError", "signal is aborted without reason");
	} else {
		duk_dup(ctx, reason_idx);
	}
	duk_put_prop_string(ctx, idx, REASON_MAGIC);
	dukky_fire_object_event(ctx, idx, "abort");
}

static duk_ret_t get_aborted(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, ABORTED_MAGIC);
	duk_push_boolean(ctx, duk_to_boolean(ctx, -1));
	return 1;
}

static duk_ret_t get_reason(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, REASON_MAGIC);
	return 1;
}

static duk_ret_t throw_if_aborted(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, ABORTED_MAGIC);
	if (duk_to_boolean(ctx, -1)) {
		duk_get_prop_string(ctx, -2, REASON_MAGIC);
		return duk_throw(ctx);
	}
	return 0;
}

/* AbortSignal.abort(reason): a signal aborted already */
static duk_ret_t static_abort(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		duk_push_undefined(ctx);
	}
	push_signal(ctx);
	abort_signal(ctx, -1, 0);
	return 1;
}

/* The tick of AbortSignal.timeout: this is the signal */
static duk_ret_t timeout_tick(duk_context *ctx)
{
	duk_push_this(ctx);
	push_named_error(ctx, "TimeoutError", "signal timed out");
	abort_signal(ctx, -2, -1);
	return 0;
}

/* AbortSignal.timeout(ms): a signal aborted ms later */
static duk_ret_t static_timeout(duk_context *ctx)
{
	duk_uint_t ms = duk_to_uint32(ctx, 0);
	push_signal(ctx);
	duk_get_global_string(ctx, "setTimeout");
	duk_push_c_function(ctx, timeout_tick, 0);
	duk_get_prop_string(ctx, -1, "bind");
	duk_dup(ctx, -2);
	duk_dup(ctx, -5);
	duk_call_method(ctx, 1);
	duk_remove(ctx, -2);
	duk_push_uint(ctx, ms);
	duk_call(ctx, 2);
	duk_pop(ctx);
	return 1;
}

/* new AbortController() */
static duk_ret_t controller_construct(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "AbortController: use new");
	}
	duk_push_object(ctx);
	duk_get_global_string(ctx, CONTROLLER_PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	push_signal(ctx);
	duk_put_prop_string(ctx, -2, SIGNAL_MAGIC);
	return 1;
}

static duk_ret_t controller_signal(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, SIGNAL_MAGIC);
	return 1;
}

/* abort(reason) */
static duk_ret_t controller_abort(duk_context *ctx)
{
	if (duk_get_top(ctx) < 1) {
		duk_push_undefined(ctx);
	}
	duk_set_top(ctx, 1);
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, SIGNAL_MAGIC);
	if (duk_is_object(ctx, -1)) {
		abort_signal(ctx, -1, 0);
	}
	return 0;
}

static void define_getter(duk_context *ctx, const char *name, duk_c_function getter)
{
	duk_push_string(ctx, name);
	duk_push_c_function(ctx, getter, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
		DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

}

void dukky_abort_install(duk_context *ctx)
{
	using namespace abort_signal;
	/* AbortSignal: on EventTarget */
	duk_push_c_function(ctx, illegal_constructor, 0);
	duk_push_object(ctx);
	duk_get_global_string(ctx, "EventTarget");
	duk_get_prop_string(ctx, -1, "prototype");
	duk_set_prototype(ctx, -3);
	duk_pop(ctx);
	define_getter(ctx, "aborted", get_aborted);
	define_getter(ctx, "reason", get_reason);
	duk_push_c_function(ctx, throw_if_aborted, 0);
	duk_put_prop_string(ctx, -2, "throwIfAborted");
	duk_push_null(ctx);
	duk_put_prop_string(ctx, -2, "onabort");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, SIGNAL_PROTOTYPE_MAGIC);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_push_c_function(ctx, static_abort, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "abort");
	duk_push_c_function(ctx, static_timeout, 1);
	duk_put_prop_string(ctx, -2, "timeout");
	duk_put_global_string(ctx, "AbortSignal");

	/* AbortController */
	duk_push_c_function(ctx, controller_construct, 0);
	duk_push_object(ctx);
	define_getter(ctx, "signal", controller_signal);
	duk_push_c_function(ctx, controller_abort, DUK_VARARGS);
	duk_put_prop_string(ctx, -2, "abort");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, CONTROLLER_PROTOTYPE_MAGIC);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "AbortController");
}
