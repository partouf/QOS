/* NetSurf on QOS: DOMException (WebIDL): new DOMException(message, name);
 * name, message and code as getters on DOMException.prototype, which
 * inherits Error.prototype; the legacy code constants on the interface and
 * its prototype. dukky_push_dom_exception and dukky_throw_dom_exception
 * give the native code one. Installed by dukky_globals.cpp. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "javascript/duktape/dukky.h"
}

/* On an exception: its name and message */
#define NAME_MAGIC MAGIC(DOM_EXCEPTION_NAME)
#define MESSAGE_MAGIC MAGIC(DOM_EXCEPTION_MESSAGE)
/* On the global object: the prototype */
#define PROTOTYPE_MAGIC MAGIC(DOM_EXCEPTION_PROTOTYPE)

namespace dom_exception_interface {

struct LegacyCode {
	const char *name;	/* the error name (WebIDL's table) */
	const char *constant;	/* its constant on the interface */
	unsigned code;
};

/* WebIDL's error names with a legacy code, and the constants without a
 * name of their own (DOMSTRING_SIZE_ERR, NO_DATA_ALLOWED_ERR,
 * VALIDATION_ERR: name nullptr) */
static const LegacyCode LEGACY_CODES[] = {
	{"IndexSizeError", "INDEX_SIZE_ERR", 1},
	{nullptr, "DOMSTRING_SIZE_ERR", 2},
	{"HierarchyRequestError", "HIERARCHY_REQUEST_ERR", 3},
	{"WrongDocumentError", "WRONG_DOCUMENT_ERR", 4},
	{"InvalidCharacterError", "INVALID_CHARACTER_ERR", 5},
	{nullptr, "NO_DATA_ALLOWED_ERR", 6},
	{"NoModificationAllowedError", "NO_MODIFICATION_ALLOWED_ERR", 7},
	{"NotFoundError", "NOT_FOUND_ERR", 8},
	{"NotSupportedError", "NOT_SUPPORTED_ERR", 9},
	{"InUseAttributeError", "INUSE_ATTRIBUTE_ERR", 10},
	{"InvalidStateError", "INVALID_STATE_ERR", 11},
	{"SyntaxError", "SYNTAX_ERR", 12},
	{"InvalidModificationError", "INVALID_MODIFICATION_ERR", 13},
	{"NamespaceError", "NAMESPACE_ERR", 14},
	{"InvalidAccessError", "INVALID_ACCESS_ERR", 15},
	{nullptr, "VALIDATION_ERR", 16},
	{"TypeMismatchError", "TYPE_MISMATCH_ERR", 17},
	{"SecurityError", "SECURITY_ERR", 18},
	{"NetworkError", "NETWORK_ERR", 19},
	{"AbortError", "ABORT_ERR", 20},
	{"URLMismatchError", "URL_MISMATCH_ERR", 21},
	{"QuotaExceededError", "QUOTA_EXCEEDED_ERR", 22},
	{"TimeoutError", "TIMEOUT_ERR", 23},
	{"InvalidNodeTypeError", "INVALID_NODE_TYPE_ERR", 24},
	{"DataCloneError", "DATA_CLONE_ERR", 25},
};

/* A name's legacy code, 0 for any other name */
static unsigned code_of(const char *name)
{
	for (const LegacyCode &legacy : LEGACY_CODES) {
		if (legacy.name != nullptr && strcmp(legacy.name, name) == 0) {
			return legacy.code;
		}
	}
	return 0;
}

/* Pushes a new exception with name and message (on the stack at
 * name_idx and message_idx, as strings) */
static void push_exception(duk_context *ctx, duk_idx_t name_idx, duk_idx_t message_idx)
{
	name_idx = duk_normalize_index(ctx, name_idx);
	message_idx = duk_normalize_index(ctx, message_idx);
	duk_push_object(ctx);
	duk_get_global_string(ctx, PROTOTYPE_MAGIC);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, name_idx);
	duk_put_prop_string(ctx, -2, NAME_MAGIC);
	duk_dup(ctx, message_idx);
	duk_put_prop_string(ctx, -2, MESSAGE_MAGIC);
	/* the stack where it was made, as an Error has it */
	duk_push_string(ctx, "stack");
	duk_push_error_object(ctx, DUK_ERR_ERROR, "%s", duk_get_string(ctx, message_idx));
	duk_get_prop_string(ctx, -1, "stack");
	duk_remove(ctx, -2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_WRITABLE |
		DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

/* new DOMException(message = "", name = "Error") */
static duk_ret_t construct(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "DOMException: use new");
	}
	duk_set_top(ctx, 2);
	if (duk_is_undefined(ctx, 0)) {
		duk_push_string(ctx, "");
		duk_replace(ctx, 0);
	} else {
		duk_to_string(ctx, 0);
	}
	if (duk_is_undefined(ctx, 1)) {
		duk_push_string(ctx, "Error");
		duk_replace(ctx, 1);
	} else {
		duk_to_string(ctx, 1);
	}
	push_exception(ctx, 1, 0);
	return 1;
}

/* Pushes this exception's internal value magic; a TypeError if this
 * isn't a DOMException */
static void push_own(duk_context *ctx, const char *magic, const char *getter)
{
	duk_push_this(ctx);
	if (!duk_is_object(ctx, -1) || !duk_get_prop_string(ctx, -1, magic)) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "DOMException.prototype.%s: not a DOMException", getter);
	}
	duk_remove(ctx, -2);
}

static duk_ret_t get_name(duk_context *ctx)
{
	push_own(ctx, NAME_MAGIC, "name");
	return 1;
}

static duk_ret_t get_message(duk_context *ctx)
{
	push_own(ctx, MESSAGE_MAGIC, "message");
	return 1;
}

static duk_ret_t get_code(duk_context *ctx)
{
	push_own(ctx, NAME_MAGIC, "code");
	duk_push_uint(ctx, code_of(duk_get_string(ctx, -1)));
	return 1;
}

static void define_getter(duk_context *ctx, const char *name, duk_c_function getter)
{
	duk_push_string(ctx, name);
	duk_push_c_function(ctx, getter, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
		DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
}

/* The legacy code constants on the object on top */
static void define_constants(duk_context *ctx)
{
	for (const LegacyCode &legacy : LEGACY_CODES) {
		duk_push_string(ctx, legacy.constant);
		duk_push_uint(ctx, legacy.code);
		duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_ENUMERABLE |
			DUK_DEFPROP_ENUMERABLE | DUK_DEFPROP_HAVE_CONFIGURABLE);
	}
}

} // namespace dom_exception_interface

void dukky_push_dom_exception(duk_context *ctx, const char *name, const char *message)
{
	duk_push_string(ctx, name);
	duk_push_string(ctx, message);
	dom_exception_interface::push_exception(ctx, -2, -1);
	duk_remove(ctx, -2);
	duk_remove(ctx, -2);
}

duk_ret_t dukky_throw_dom_exception(duk_context *ctx, const char *name, const char *message)
{
	dukky_push_dom_exception(ctx, name, message);
	return duk_throw(ctx);
}

void dukky_dom_exception_install(duk_context *ctx)
{
	duk_push_c_function(ctx, dom_exception_interface::construct, 2);
	dom_exception_interface::define_constants(ctx);
	duk_push_object(ctx);
	duk_get_global_string(ctx, "Error");
	duk_get_prop_string(ctx, -1, "prototype");
	duk_set_prototype(ctx, -3);
	duk_pop(ctx);
	dom_exception_interface::define_getter(ctx, "name", dom_exception_interface::get_name);
	dom_exception_interface::define_getter(ctx, "message", dom_exception_interface::get_message);
	dom_exception_interface::define_getter(ctx, "code", dom_exception_interface::get_code);
	dom_exception_interface::define_constants(ctx);
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, PROTOTYPE_MAGIC);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "DOMException");
}
