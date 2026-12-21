/* NetSurf on QOS: focus for scripts (HTML Standard, the focus update
 * steps, simplified): element.focus() and blur(), document.activeElement
 * and hasFocus(), window.focus() and blur(). The focused element is kept on
 * the global object; focusing fires blur and focusout at the old one, then
 * focus and focusin at the new one (libdom's dispatch, so listeners see
 * them). Only focusable elements take focus: links and areas with an href,
 * form controls that aren't disabled, iframes, and elements with a
 * tabindex or contenteditable. Not yet: NetSurf's own caret in a text
 * field follows it. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* On the global object: the focused element's object */
#define FOCUSED_MAGIC MAGIC(FOCUSED_ELEMENT)

namespace focus {

static bool has_attribute(dom_node *node, const char *name)
{
	dom_string *attribute = nullptr;
	bool has = false;
	if (dom_string_create(reinterpret_cast<const uint8_t *>(name), strlen(name), &attribute) == DOM_NO_ERR) {
		dom_element_has_attribute(reinterpret_cast<dom_element *>(node), attribute, &has);
		dom_string_unref(attribute);
	}
	return has;
}

static bool is_focusable(dom_node *node)
{
	dom_html_element_type type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	if (dom_html_element_get_tag_type(reinterpret_cast<dom_html_element *>(node), &type) != DOM_NO_ERR) {
		return false;
	}
	if (has_attribute(node, "tabindex") || has_attribute(node, "contenteditable")) {
		return true;
	}
	switch (type) {
	case DOM_HTML_ELEMENT_TYPE_A:
	case DOM_HTML_ELEMENT_TYPE_AREA:
		return has_attribute(node, "href");
	case DOM_HTML_ELEMENT_TYPE_INPUT:
	case DOM_HTML_ELEMENT_TYPE_SELECT:
	case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
	case DOM_HTML_ELEMENT_TYPE_BUTTON:
		return !has_attribute(node, "disabled");
	case DOM_HTML_ELEMENT_TYPE_IFRAME:
		return true;
	default:
		return false;
	}
}

/* Fires an event named type at node */
static void fire(dom_node *node, const char *type, bool bubbles)
{
	dom_string *type_string = nullptr;
	dom_event *event = nullptr;
	if (dom_string_create(reinterpret_cast<const uint8_t *>(type), strlen(type), &type_string) != DOM_NO_ERR) {
		return;
	}
	if (dom_event_create(&event) == DOM_NO_ERR) {
		if (dom_event_init(event, type_string, bubbles, false) == DOM_NO_ERR) {
			bool success = false;
			dom_event_target_dispatch_event(node, event, &success);
		}
		dom_event_unref(event);
	}
	dom_string_unref(type_string);
}

/* The node of the element object at idx, or NULL */
static dom_node *node_of(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_object(ctx, idx)) {
		return nullptr;
	}
	duk_get_prop_string(ctx, idx, PRIVATE_MAGIC);
	auto priv = static_cast<node_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return priv != nullptr ? priv->node : nullptr;
}

/* Pushes the focused element's object (or undefined) */
static void push_focused(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, FOCUSED_MAGIC);
	duk_remove(ctx, -2);
}

static void set_focused(duk_context *ctx, duk_idx_t idx)
{
	idx = duk_normalize_index(ctx, idx);
	duk_push_global_object(ctx);
	duk_dup(ctx, idx);
	duk_put_prop_string(ctx, -2, FOCUSED_MAGIC);
	duk_pop(ctx);
}

static bool is_connected(dom_node *node)
{
	dom_node *at = dom_node_ref(node);
	for (;;) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node *parent = nullptr;
		if (dom_node_get_node_type(at, &type) == DOM_NO_ERR && type == DOM_DOCUMENT_NODE) {
			dom_node_unref(at);
			return true;
		}
		if (dom_node_get_parent_node(at, &parent) != DOM_NO_ERR || parent == nullptr) {
			dom_node_unref(at);
			return false;
		}
		dom_node_unref(at);
		at = parent;
	}
}

}

/* element.focus() */
duk_ret_t dukky_focus_element(duk_context *ctx, struct dom_node *node)
{
	using namespace focus;
	if (!is_focusable(node) || !is_connected(node)) {
		return 0;
	}
	push_focused(ctx);
	dom_node *old = node_of(ctx, -1);
	if (old == node) {
		return 0;
	}
	if (old != nullptr) {
		fire(old, "blur", false);
		fire(old, "focusout", true);
	}
	duk_push_this(ctx);
	set_focused(ctx, -1);
	fire(node, "focus", false);
	fire(node, "focusin", true);
	return 0;
}

/* element.blur() */
duk_ret_t dukky_blur_element(duk_context *ctx, struct dom_node *node)
{
	using namespace focus;
	push_focused(ctx);
	if (node_of(ctx, -1) != node) {
		return 0;
	}
	duk_push_undefined(ctx);
	set_focused(ctx, -1);
	fire(node, "blur", false);
	fire(node, "focusout", true);
	return 0;
}

/* document.activeElement: the focused element, else the body (or null) */
duk_ret_t dukky_active_element(duk_context *ctx, struct dom_node *document)
{
	using namespace focus;
	push_focused(ctx);
	dom_node *focused = node_of(ctx, -1);
	if (focused != nullptr && is_connected(focused)) {
		return 1;
	}
	duk_pop(ctx);
	dom_html_element *body = nullptr;
	if (dom_html_document_get_body(reinterpret_cast<dom_html_document *>(document), &body) == DOM_NO_ERR &&
			body != nullptr) {
		dukky_push_node(ctx, reinterpret_cast<dom_node *>(body));
		dom_node_unref(body);
	} else {
		duk_push_null(ctx);
	}
	return 1;
}
