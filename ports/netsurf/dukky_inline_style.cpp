/* NetSurf on QOS: HTMLElement.style (CSSOM): a CSSStyleDeclaration over the
 * element's style attribute, which holds the declarations: each access
 * parses it, so the two always agree, and each change writes it back (the
 * page is restyled: html_schedule_rebox). The members of the interface,
 * and the properties by name (fontSize, font-size, cssFloat) through a
 * Proxy, whose `in` is true for the CSS properties named here. Shorthands
 * aren't expanded (margin doesn't give margin-left) and values aren't
 * checked (libcss ignores what it can't use when styling). Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "utils/corestrings.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* On an element's JS object: its declaration (the same each time) */
#define STYLE_MAGIC MAGIC(INLINE_STYLE)
/* On a declaration's target: its element (a reference held) */
#define ELEMENT_MAGIC MAGIC(INLINE_STYLE_ELEMENT)
/* On the global object: the Proxy's traps */
#define HANDLER_MAGIC MAGIC(INLINE_STYLE_HANDLER)
/* On the traps: Reflect */
#define REFLECT_MAGIC MAGIC(INLINE_STYLE_REFLECT)

namespace inline_style {

/* A growing string; nothing to destroy across a Duktape error: release()
 * first */
struct Text {
	char *data = nullptr;
	size_t length = 0;
	size_t capacity = 0;
	bool has_failed = false;

	void add(const char *text, size_t count)
	{
		if (has_failed) {
			return;
		}
		if (length + count + 1 > capacity) {
			size_t grown = capacity * 2 > length + count + 1 ? capacity * 2 : length + count + 1;
			auto *bigger = static_cast<char *>(realloc(data, grown));
			if (bigger == nullptr) {
				has_failed = true;
				return;
			}
			data = bigger;
			capacity = grown;
		}
		memcpy(data + length, text, count);
		length += count;
		data[length] = '\0';
	}
	void add(const char *text) { add(text, strlen(text)); }
	void release()
	{
		free(data);
		data = nullptr;
		length = capacity = 0;
	}
};

/* One declaration: name (lower case unless custom), value, importance;
 * the strings point into Declarations::text */
struct Declaration {
	const char *name;
	size_t name_length;
	const char *value;
	size_t value_length;
	bool important;
};

/* The declarations of a style attribute, in order, each name once (the
 * last one wins) */
struct Declarations {
	char *text = nullptr;	/* a copy of the attribute, names lowered */
	Declaration *items = nullptr;
	size_t count = 0;
	bool has_failed = false;

	void release()
	{
		free(text);
		free(items);
		text = nullptr;
		items = nullptr;
		count = 0;
	}
	/* the declaration named name, or count */
	size_t find(const char *name, size_t length) const
	{
		for (size_t i = 0; i < count; i++) {
			if (items[i].name_length == length && memcmp(items[i].name, name, length) == 0) {
				return i;
			}
		}
		return count;
	}
};

static bool is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static void trim(const char *&start, size_t &length)
{
	while (length > 0 && is_space(*start)) {
		start++;
		length--;
	}
	while (length > 0 && is_space(start[length - 1])) {
		length--;
	}
}

/* Parses "name: value [!important]; ..." (outside quotes, brackets and
 * comments) */
static void parse(Declarations &out, const char *source, size_t length)
{
	out.text = static_cast<char *>(malloc(length + 1));
	out.items = static_cast<Declaration *>(calloc(length / 2 + 1, sizeof(Declaration)));
	if (out.text == nullptr || out.items == nullptr) {
		out.has_failed = true;
		return;
	}
	memcpy(out.text, source, length);
	out.text[length] = '\0';
	size_t start = 0;
	for (size_t i = 0; i <= length;) {
		/* the end of this declaration */
		char quote = 0;
		int depth = 0;
		size_t colon = SIZE_MAX;
		size_t end = start;
		for (; end < length; end++) {
			char c = out.text[end];
			if (quote != 0) {
				if (c == '\\' && end + 1 < length) {
					end++;
				} else if (c == quote) {
					quote = 0;
				}
			} else if (c == '"' || c == '\'') {
				quote = c;
			} else if (c == '/' && end + 1 < length && out.text[end + 1] == '*') {
				const char *close = strstr(out.text + end + 2, "*/");
				end = close != nullptr ? static_cast<size_t>(close - out.text) + 1 : length - 1;
			} else if (c == '(' || c == '[' || c == '{') {
				depth++;
			} else if ((c == ')' || c == ']' || c == '}') && depth > 0) {
				depth--;
			} else if (c == ':' && depth == 0 && colon == SIZE_MAX) {
				colon = end;
			} else if (c == ';' && depth == 0) {
				break;
			}
		}
		if (colon != SIZE_MAX) {
			Declaration d{};
			d.name = out.text + start;
			d.name_length = colon - start;
			d.value = out.text + colon + 1;
			d.value_length = end - colon - 1;
			trim(d.name, d.name_length);
			trim(d.value, d.value_length);
			/* !important */
			if (d.value_length >= 10) {
				const char *at = d.value + d.value_length;
				size_t left = d.value_length;
				if (strncasecmp(at - 9, "important", 9) == 0) {
					left -= 9;
					while (left > 0 && is_space(d.value[left - 1])) {
						left--;
					}
					if (left > 0 && d.value[left - 1] == '!') {
						d.important = true;
						d.value_length = left - 1;
						trim(d.value, d.value_length);
					}
				}
			}
			bool is_custom = d.name_length > 2 && d.name[0] == '-' && d.name[1] == '-';
			if (!is_custom) {
				for (size_t k = 0; k < d.name_length; k++) {
					char *c = const_cast<char *>(d.name) + k;
					if (*c >= 'A' && *c <= 'Z') {
						*c = static_cast<char>(*c - 'A' + 'a');
					}
				}
			}
			if (d.name_length > 0 && d.value_length > 0) {
				size_t existing = out.find(d.name, d.name_length);
				if (existing < out.count) {
					memmove(out.items + existing, out.items + existing + 1,
						(out.count - existing - 1) * sizeof(Declaration));
					out.count--;
				}
				out.items[out.count++] = d;
			}
		}
		start = end + 1;
		i = start;
		if (end >= length) {
			break;
		}
	}
}

/* The serialization: "name: value; name: value !important;" */
static void serialize(Text &out, const Declarations &declarations)
{
	for (size_t i = 0; i < declarations.count; i++) {
		const Declaration &d = declarations.items[i];
		out.add(i == 0 ? "" : " ");
		out.add(d.name, d.name_length);
		out.add(": ");
		out.add(d.value, d.value_length);
		out.add(d.important ? " !important;" : ";");
	}
}

/* The CSS properties known by name (for `in` and access by name) */
static const char *const known[] = {
	"accent-color", "align-content", "align-items", "align-self", "all", "animation", "animation-delay",
	"animation-direction", "animation-duration", "animation-fill-mode", "animation-iteration-count",
	"animation-name", "animation-play-state", "animation-timing-function", "appearance", "aspect-ratio",
	"backdrop-filter", "backface-visibility", "background", "background-attachment", "background-blend-mode",
	"background-clip", "background-color", "background-image", "background-origin", "background-position",
	"background-position-x", "background-position-y", "background-repeat", "background-size", "block-size",
	"border", "border-bottom", "border-bottom-color", "border-bottom-left-radius", "border-bottom-right-radius",
	"border-bottom-style", "border-bottom-width", "border-collapse", "border-color", "border-image",
	"border-left", "border-left-color", "border-left-style", "border-left-width", "border-radius",
	"border-right", "border-right-color", "border-right-style", "border-right-width", "border-spacing",
	"border-style", "border-top", "border-top-color", "border-top-left-radius", "border-top-right-radius",
	"border-top-style", "border-top-width", "border-width", "bottom", "box-shadow", "box-sizing",
	"break-after", "break-before", "break-inside", "caption-side", "caret-color", "clear", "clip",
	"clip-path", "color", "color-scheme", "column-count", "column-fill", "column-gap", "column-rule",
	"column-rule-color", "column-rule-style", "column-rule-width", "column-span", "column-width", "columns",
	"contain", "content", "counter-increment", "counter-reset", "cursor", "direction", "display",
	"empty-cells", "fill", "fill-opacity", "filter", "flex", "flex-basis", "flex-direction", "flex-flow",
	"flex-grow", "flex-shrink", "flex-wrap", "float", "font", "font-family", "font-feature-settings",
	"font-kerning", "font-size", "font-size-adjust", "font-stretch", "font-style", "font-variant",
	"font-variant-ligatures", "font-weight", "gap", "grid", "grid-area", "grid-auto-columns",
	"grid-auto-flow", "grid-auto-rows", "grid-column", "grid-column-end", "grid-column-gap",
	"grid-column-start", "grid-gap", "grid-row", "grid-row-end", "grid-row-gap", "grid-row-start",
	"grid-template", "grid-template-areas", "grid-template-columns", "grid-template-rows", "height",
	"hyphens", "image-rendering", "inline-size", "inset", "isolation", "justify-content", "justify-items",
	"justify-self", "left", "letter-spacing", "line-break", "line-height", "list-style", "list-style-image",
	"list-style-position", "list-style-type", "margin", "margin-block", "margin-bottom", "margin-inline",
	"margin-left", "margin-right", "margin-top", "mask", "max-block-size", "max-height", "max-inline-size",
	"max-width", "min-block-size", "min-height", "min-inline-size", "min-width", "mix-blend-mode",
	"object-fit", "object-position", "opacity", "order", "orphans", "outline", "outline-color",
	"outline-offset", "outline-style", "outline-width", "overflow", "overflow-anchor", "overflow-wrap",
	"overflow-x", "overflow-y", "overscroll-behavior", "padding", "padding-block", "padding-bottom",
	"padding-inline", "padding-left", "padding-right", "padding-top", "page-break-after",
	"page-break-before", "page-break-inside", "perspective", "perspective-origin", "place-content",
	"place-items", "place-self", "pointer-events", "position", "quotes", "resize", "right", "rotate",
	"row-gap", "scale", "scroll-behavior", "scrollbar-color", "scrollbar-width", "stroke", "stroke-width",
	"tab-size", "table-layout", "text-align", "text-align-last", "text-decoration", "text-decoration-color",
	"text-decoration-line", "text-decoration-style", "text-indent", "text-overflow", "text-rendering",
	"text-shadow", "text-transform", "text-underline-offset", "top", "touch-action", "transform",
	"transform-origin", "transform-style", "transition", "transition-delay", "transition-duration",
	"transition-property", "transition-timing-function", "translate", "unicode-bidi", "user-select",
	"vertical-align", "visibility", "white-space", "widows", "width", "will-change", "word-break",
	"word-spacing", "word-wrap", "writing-mode", "z-index", "zoom",
};

static bool is_known(const char *name, size_t length)
{
	for (const char *candidate : known) {
		if (strlen(candidate) == length && memcmp(candidate, name, length) == 0) {
			return true;
		}
	}
	return false;
}

/* The property of a key: a known property's dashed name (font-size) or
 * IDL attribute (fontSize, cssFloat) into name; false if it names none */
static bool property_of_key(const char *key, size_t length, Text &name)
{
	if (length == 8 && memcmp(key, "cssFloat", 8) == 0) {
		name.add("float");
		return true;
	}
	for (size_t i = 0; i < length; i++) {
		char c = key[i];
		if (c >= 'A' && c <= 'Z') {
			name.add("-");
			char lower = static_cast<char>(c - 'A' + 'a');
			name.add(&lower, 1);
		} else {
			name.add(&c, 1);
		}
	}
	return !name.has_failed && is_known(name.data, name.length);
}

/* The element of the declaration's target at idx, or NULL */
static dom_node *element_of(duk_context *ctx, duk_idx_t idx)
{
	duk_get_prop_string(ctx, idx, ELEMENT_MAGIC);
	auto element = static_cast<dom_node *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return element;
}

/* The declarations of the element's style attribute */
static void read(Declarations &out, dom_node *element)
{
	dom_string *value = nullptr;
	if (element != nullptr && dom_element_get_attribute(element, corestring_dom_style, &value) == DOM_NO_ERR &&
			value != nullptr) {
		parse(out, dom_string_data(value), dom_string_byte_length(value));
		dom_string_unref(value);
	} else {
		parse(out, "", 0);
	}
}

/* Writes the declarations into the element's style attribute */
static bool write(dom_node *element, const Declarations &declarations)
{
	Text text;
	serialize(text, declarations);
	dom_string *value = nullptr;
	bool done = !text.has_failed &&
		dom_string_create(reinterpret_cast<const uint8_t *>(text.data != nullptr ? text.data : ""), text.length,
			&value) == DOM_NO_ERR;
	text.release();
	if (done) {
		done = dom_element_set_attribute(element, corestring_dom_style, value) == DOM_NO_ERR;
		dom_string_unref(value);
	}
	return done;
}

/* Pushes the value of the property name (dashed), "" if not set */
static void push_value(duk_context *ctx, dom_node *element, const char *name, size_t length, bool priority)
{
	Declarations declarations;
	read(declarations, element);
	size_t at = declarations.find(name, length);
	if (at < declarations.count) {
		const Declaration &d = declarations.items[at];
		if (priority) {
			duk_push_string(ctx, d.important ? "important" : "");
		} else {
			duk_push_lstring(ctx, d.value, d.value_length);
		}
	} else {
		duk_push_string(ctx, "");
	}
	declarations.release();
}

/* Sets (or, with an empty value, removes) the property name; false if it
 * couldn't be done */
static bool set_value(dom_node *element, const char *name, size_t name_length, const char *value,
	size_t value_length, bool important)
{
	Declarations declarations;
	read(declarations, element);
	if (declarations.has_failed) {
		declarations.release();
		return false;
	}
	/* a declaration on its own, parsed (so the name is lowered) */
	Text one;
	one.add(name, name_length);
	one.add(": ");
	one.add(value, value_length);
	Declarations added;
	parse(added, one.data != nullptr ? one.data : "", one.length);
	size_t existing = declarations.find(added.count > 0 ? added.items[0].name : name,
		added.count > 0 ? added.items[0].name_length : name_length);
	/* (into a bigger copy: the new strings point into added) */
	auto *items = static_cast<Declaration *>(calloc(declarations.count + 1, sizeof(Declaration)));
	bool done = items != nullptr && !one.has_failed && !added.has_failed;
	if (done) {
		size_t count = 0;
		for (size_t i = 0; i < declarations.count; i++) {
			if (i != existing) {
				items[count++] = declarations.items[i];
			}
		}
		if (added.count > 0) {
			Declaration d = added.items[0];
			d.important = important;
			if (existing < declarations.count) {
				/* in its place */
				memmove(items + existing + 1, items + existing, (count - existing) * sizeof(Declaration));
				items[existing] = d;
			} else {
				items[count] = d;
			}
			count++;
		}
		Declarations result;
		result.items = items;
		result.count = count;
		done = write(element, result);
	}
	free(items);
	added.release();
	one.release();
	declarations.release();
	return done;
}

/* -- The members ------------------------------------------------------------ */

/* The lower-cased property name at idx into name (custom ones as they are) */
static void name_at(duk_context *ctx, duk_idx_t idx, Text &name)
{
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, idx, &length);
	bool is_custom = length > 2 && text[0] == '-' && text[1] == '-';
	for (size_t i = 0; i < length; i++) {
		char c = text[i];
		if (!is_custom && c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		name.add(&c, 1);
	}
}

static duk_ret_t get_property_value(duk_context *ctx)
{
	Text name;
	name_at(ctx, 0, name);
	duk_push_this(ctx);
	dom_node *element = element_of(ctx, -1);
	push_value(ctx, element, name.data != nullptr ? name.data : "", name.length, false);
	name.release();
	return 1;
}

static duk_ret_t get_property_priority(duk_context *ctx)
{
	Text name;
	name_at(ctx, 0, name);
	duk_push_this(ctx);
	dom_node *element = element_of(ctx, -1);
	push_value(ctx, element, name.data != nullptr ? name.data : "", name.length, true);
	name.release();
	return 1;
}

/* setProperty(property, value, priority = "") */
static duk_ret_t set_property(duk_context *ctx)
{
	duk_idx_t count = duk_get_top(ctx);
	if (count < 2) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "setProperty: 2 arguments required");
	}
	Text name;
	name_at(ctx, 0, name);
	duk_size_t value_length = 0;
	const char *value = duk_is_null(ctx, 1) ? "" : duk_to_lstring(ctx, 1, &value_length);
	duk_size_t priority_length = 0;
	const char *priority = count >= 3 && !duk_is_undefined(ctx, 2) && !duk_is_null(ctx, 2)
		? duk_to_lstring(ctx, 2, &priority_length) : "";
	bool important = priority_length == 9 && strncasecmp(priority, "important", 9) == 0;
	duk_push_this(ctx);
	dom_node *element = element_of(ctx, -1);
	/* an unknown priority: nothing (CSSOM) */
	if (element != nullptr && (priority_length == 0 || important)) {
		set_value(element, name.data != nullptr ? name.data : "", name.length, value, value_length, important);
	}
	name.release();
	return 0;
}

/* removeProperty(property): the old value */
static duk_ret_t remove_property(duk_context *ctx)
{
	Text name;
	name_at(ctx, 0, name);
	duk_push_this(ctx);
	dom_node *element = element_of(ctx, -1);
	push_value(ctx, element, name.data != nullptr ? name.data : "", name.length, false);
	if (element != nullptr) {
		set_value(element, name.data != nullptr ? name.data : "", name.length, "", 0, false);
	}
	name.release();
	return 1;
}

static duk_ret_t item(duk_context *ctx)
{
	duk_uint_t index = duk_to_uint32(ctx, 0);
	duk_push_this(ctx);
	Declarations declarations;
	read(declarations, element_of(ctx, -1));
	if (index < declarations.count) {
		duk_push_lstring(ctx, declarations.items[index].name, declarations.items[index].name_length);
	} else {
		duk_push_string(ctx, "");
	}
	declarations.release();
	return 1;
}

static duk_ret_t get_length(duk_context *ctx)
{
	duk_push_this(ctx);
	Declarations declarations;
	read(declarations, element_of(ctx, -1));
	duk_push_uint(ctx, static_cast<duk_uint_t>(declarations.count));
	declarations.release();
	return 1;
}

static duk_ret_t get_css_text(duk_context *ctx)
{
	duk_push_this(ctx);
	Declarations declarations;
	read(declarations, element_of(ctx, -1));
	Text text;
	serialize(text, declarations);
	declarations.release();
	duk_push_lstring(ctx, text.data != nullptr ? text.data : "", text.length);
	text.release();
	return 1;
}

static duk_ret_t set_css_text(duk_context *ctx)
{
	duk_size_t length = 0;
	const char *text = duk_is_null(ctx, 0) ? "" : duk_to_lstring(ctx, 0, &length);
	duk_push_this(ctx);
	dom_node *element = element_of(ctx, -1);
	if (element != nullptr) {
		Declarations declarations;
		parse(declarations, text, length);
		if (!declarations.has_failed) {
			write(element, declarations);
		}
		declarations.release();
	}
	return 0;
}

static duk_ret_t push_null(duk_context *ctx)
{
	duk_push_null(ctx);
	return 1;
}

static duk_ret_t finalize(duk_context *ctx)
{
	dom_node *element = element_of(ctx, 0);
	if (element != nullptr) {
		dom_node_unref(element);
		duk_push_pointer(ctx, nullptr);
		duk_put_prop_string(ctx, 0, ELEMENT_MAGIC);
	}
	return 0;
}

/* -- The traps: target, key, ... -------------------------------------------- */

static duk_ret_t forward(duk_context *ctx, const char *method, duk_idx_t count)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, REFLECT_MAGIC);
	duk_get_prop_string(ctx, -1, method);
	duk_dup(ctx, -2);
	for (duk_idx_t i = 0; i < count; i++) {
		duk_dup(ctx, i);
	}
	duk_call_method(ctx, count);
	return 1;
}

/* The property the key at idx names, into name */
static bool key_property(duk_context *ctx, duk_idx_t idx, Text &name)
{
	if (!duk_is_string(ctx, idx)) {
		return false;
	}
	duk_size_t length = 0;
	const char *key = duk_get_lstring(ctx, idx, &length);
	return property_of_key(key, length, name);
}

static duk_ret_t trap_get(duk_context *ctx)
{
	Text name;
	if (!key_property(ctx, 1, name)) {
		name.release();
		return forward(ctx, "get", 3);
	}
	push_value(ctx, element_of(ctx, 0), name.data, name.length, false);
	name.release();
	return 1;
}

static duk_ret_t trap_set(duk_context *ctx)
{
	Text name;
	if (!key_property(ctx, 1, name)) {
		name.release();
		return forward(ctx, "set", 4);
	}
	duk_size_t value_length = 0;
	const char *value = duk_is_null(ctx, 2) ? "" : duk_to_lstring(ctx, 2, &value_length);
	dom_node *element = element_of(ctx, 0);
	if (element != nullptr) {
		set_value(element, name.data, name.length, value, value_length, false);
	}
	name.release();
	duk_push_boolean(ctx, true);
	return 1;
}

static duk_ret_t trap_has(duk_context *ctx)
{
	Text name;
	bool is_property = key_property(ctx, 1, name);
	name.release();
	if (is_property) {
		duk_push_boolean(ctx, true);
		return 1;
	}
	return forward(ctx, "has", 2);
}

static void push_handler(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, HANDLER_MAGIC);
	if (duk_is_object(ctx, -1)) {
		duk_remove(ctx, -2);
		return;
	}
	duk_pop(ctx);
	duk_push_object(ctx);
	duk_push_c_function(ctx, trap_get, 3);
	duk_put_prop_string(ctx, -2, "get");
	duk_push_c_function(ctx, trap_set, 4);
	duk_put_prop_string(ctx, -2, "set");
	duk_push_c_function(ctx, trap_has, 2);
	duk_put_prop_string(ctx, -2, "has");
	duk_get_global_string(ctx, "Reflect");
	duk_put_prop_string(ctx, -2, REFLECT_MAGIC);
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, HANDLER_MAGIC);
	duk_remove(ctx, -2);
}

}

/* The style of the element (this): the same object each time */
duk_ret_t dukky_inline_style_push(duk_context *ctx, struct dom_node *element)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, STYLE_MAGIC);
	if (duk_is_object(ctx, -1)) {
		duk_remove(ctx, -2);
		return 1;
	}
	duk_pop(ctx);
	if (dukky_create_object(ctx, PROTO_NAME(CSSSTYLEDECLARATION), 0) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "the declaration couldn't be made");
	}
	duk_push_pointer(ctx, dom_node_ref(element));
	duk_put_prop_string(ctx, -2, ELEMENT_MAGIC);
	duk_push_c_function(ctx, inline_style::finalize, 1);
	duk_set_finalizer(ctx, -2);
	static const struct {
		const char *name;
		duk_c_function function;
		duk_idx_t count;
	} methods[] = {
		{"getPropertyValue", inline_style::get_property_value, 1},
		{"getPropertyPriority", inline_style::get_property_priority, 1},
		{"setProperty", inline_style::set_property, DUK_VARARGS},
		{"removeProperty", inline_style::remove_property, 1},
		{"item", inline_style::item, 1},
	};
	for (const auto &method : methods) {
		duk_push_c_function(ctx, method.function, method.count);
		duk_put_prop_string(ctx, -2, method.name);
	}
	static const struct {
		const char *name;
		duk_c_function getter;
		duk_c_function setter;
	} attributes[] = {
		{"length", inline_style::get_length, nullptr},
		{"cssText", inline_style::get_css_text, inline_style::set_css_text},
		{"parentRule", inline_style::push_null, nullptr},
	};
	for (const auto &attribute : attributes) {
		duk_push_string(ctx, attribute.name);
		duk_push_c_function(ctx, attribute.getter, 0);
		duk_uint_t flags = DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
			DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE;
		if (attribute.setter != nullptr) {
			duk_push_c_function(ctx, attribute.setter, 1);
			flags |= DUK_DEFPROP_HAVE_SETTER;
		}
		duk_def_prop(ctx, -2 - (attribute.setter != nullptr ? 2 : 1), flags);
	}
	inline_style::push_handler(ctx);
	duk_push_proxy(ctx, 0);
	/* kept on the element's object: the same declaration each time */
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, STYLE_MAGIC);
	duk_remove(ctx, -2);
	return 1;
}
