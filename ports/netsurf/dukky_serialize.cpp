/* NetSurf on QOS: HTML serialization (the HTML Standard's "serializing
 * HTML fragments") for Element.innerHTML's and outerHTML's getters:
 * elements with their attributes, void elements without an end tag, text
 * escaped except inside the raw text elements (script, style, ...),
 * comments, processing instructions and doctypes. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <initializer_list>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "javascript/duktape/dukky.h"
}

namespace serialize {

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
	void add(dom_string *text)
	{
		if (text != nullptr) {
			add(dom_string_data(text), dom_string_byte_length(text));
		}
	}
	void release()
	{
		free(data);
		data = nullptr;
		length = capacity = 0;
	}
};

/* Escapes &, U+00A0 and, in attribute values ", in text < and > */
static void add_escaped(Text &out, dom_string *text, bool attribute)
{
	if (text == nullptr) {
		return;
	}
	const char *data = dom_string_data(text);
	size_t length = dom_string_byte_length(text);
	size_t from = 0;
	for (size_t i = 0; i < length; i++) {
		const char *replacement = nullptr;
		size_t skip = 1;
		unsigned char c = static_cast<unsigned char>(data[i]);
		if (c == '&') {
			replacement = "&amp;";
		} else if (c == 0xc2 && i + 1 < length && static_cast<unsigned char>(data[i + 1]) == 0xa0) {
			replacement = "&nbsp;";
			skip = 2;
		} else if (attribute && c == '"') {
			replacement = "&quot;";
		} else if (!attribute && c == '<') {
			replacement = "&lt;";
		} else if (!attribute && c == '>') {
			replacement = "&gt;";
		}
		if (replacement != nullptr) {
			out.add(data + from, i - from);
			out.add(replacement);
			i += skip - 1;
			from = i + 1;
		}
	}
	out.add(data + from, length - from);
}

static bool is_one_of(dom_string *name, std::initializer_list<const char *> names)
{
	if (name == nullptr) {
		return false;
	}
	const char *data = dom_string_data(name);
	size_t length = dom_string_byte_length(name);
	for (const char *candidate : names) {
		if (strlen(candidate) == length && strncasecmp(candidate, data, length) == 0) {
			return true;
		}
	}
	return false;
}

/* An HTML element's local name, another's qualified name */
static dom_string *tag_name_of(dom_node *element)
{
	dom_string *ns = nullptr;
	dom_string *name = nullptr;
	bool is_html = dom_node_get_namespace(element, &ns) == DOM_NO_ERR &&
		(ns == nullptr || dom_string_isequal(ns, dom_namespaces[DOM_NAMESPACE_HTML]));
	if (ns != nullptr) {
		dom_string_unref(ns);
	}
	if (is_html) {
		dom_string *local = nullptr;
		if (dom_node_get_local_name(element, &local) != DOM_NO_ERR || local == nullptr) {
			name = nullptr;
		} else if (dom_string_tolower(local, true, &name) != DOM_NO_ERR) {
			/* (libdom keeps HTML elements' names in upper case) */
			name = nullptr;
		}
		if (local != nullptr) {
			dom_string_unref(local);
		}
	} else if (dom_node_get_node_name(element, &name) != DOM_NO_ERR) {
		name = nullptr;
	}
	return name;
}

static void add_node(Text &out, dom_node *node, dom_string *parent_name);

static void add_children(Text &out, dom_node *node, dom_string *name)
{
	dom_node *child = nullptr;
	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return;
	}
	while (child != nullptr && !out.has_failed) {
		add_node(out, child, name);
		dom_node *next = nullptr;
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = nullptr;
		}
		dom_node_unref(child);
		child = next;
	}
	if (child != nullptr) {
		dom_node_unref(child);
	}
}

static void add_element(Text &out, dom_node *element)
{
	dom_string *name = tag_name_of(element);
	out.add("<");
	out.add(name);
	dom_namednodemap *attributes = nullptr;
	if (dom_node_get_attributes(element, &attributes) == DOM_NO_ERR && attributes != nullptr) {
		uint32_t count = 0;
		dom_namednodemap_get_length(attributes, &count);
		for (uint32_t i = 0; i < count; i++) {
			dom_node *attribute = nullptr;
			if (dom_namednodemap_item(attributes, i, &attribute) != DOM_NO_ERR || attribute == nullptr) {
				continue;
			}
			dom_string *attribute_name = nullptr;
			dom_string *value = nullptr;
			dom_attr_get_name(reinterpret_cast<dom_attr *>(attribute), &attribute_name);
			dom_attr_get_value(reinterpret_cast<dom_attr *>(attribute), &value);
			out.add(" ");
			out.add(attribute_name);
			out.add("=\"");
			add_escaped(out, value, true);
			out.add("\"");
			if (attribute_name != nullptr) {
				dom_string_unref(attribute_name);
			}
			if (value != nullptr) {
				dom_string_unref(value);
			}
			dom_node_unref(attribute);
		}
		dom_namednodemap_unref(attributes);
	}
	out.add(">");
	if (!is_one_of(name, {"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img",
			"input", "keygen", "link", "meta", "param", "source", "track", "wbr"})) {
		add_children(out, element, name);
		out.add("</");
		out.add(name);
		out.add(">");
	}
	if (name != nullptr) {
		dom_string_unref(name);
	}
}

static void add_node(Text &out, dom_node *node, dom_string *parent_name)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR) {
		return;
	}
	dom_string *data = nullptr;
	switch (type) {
	case DOM_ELEMENT_NODE:
		add_element(out, node);
		break;
	case DOM_TEXT_NODE:
	case DOM_CDATA_SECTION_NODE:
		if (dom_characterdata_get_data(reinterpret_cast<dom_characterdata *>(node), &data) == DOM_NO_ERR) {
			if (is_one_of(parent_name, {"style", "script", "xmp", "iframe", "noembed", "noframes", "plaintext",
					"noscript"})) {
				out.add(data);
			} else {
				add_escaped(out, data, false);
			}
		}
		break;
	case DOM_COMMENT_NODE:
		if (dom_characterdata_get_data(reinterpret_cast<dom_characterdata *>(node), &data) == DOM_NO_ERR) {
			out.add("<!--");
			out.add(data);
			out.add("-->");
		}
		break;
	case DOM_PROCESSING_INSTRUCTION_NODE: {
		dom_string *target = nullptr;
		dom_node_get_node_name(node, &target);
		dom_node_get_node_value(node, &data);
		out.add("<?");
		out.add(target);
		out.add(" ");
		out.add(data);
		out.add(">");
		if (target != nullptr) {
			dom_string_unref(target);
		}
		break;
	}
	case DOM_DOCUMENT_TYPE_NODE:
		dom_node_get_node_name(node, &data);
		out.add("<!DOCTYPE ");
		out.add(data);
		out.add(">");
		break;
	default:
		break;
	}
	if (data != nullptr) {
		dom_string_unref(data);
	}
}

}

/* Pushes the HTML of the node's children (innerHTML) or of the node with
 * them (outerHTML) */
duk_ret_t dukky_push_html(duk_context *ctx, struct dom_node *node, bool outer)
{
	serialize::Text out;
	if (outer) {
		dom_node *parent = nullptr;
		dom_string *parent_name = nullptr;
		if (dom_node_get_parent_node(node, &parent) == DOM_NO_ERR && parent != nullptr) {
			dom_node_type type = DOM_ELEMENT_NODE;
			if (dom_node_get_node_type(parent, &type) == DOM_NO_ERR && type == DOM_ELEMENT_NODE) {
				parent_name = serialize::tag_name_of(parent);
			}
			dom_node_unref(parent);
		}
		serialize::add_node(out, node, parent_name);
		if (parent_name != nullptr) {
			dom_string_unref(parent_name);
		}
	} else {
		dom_string *name = nullptr;
		dom_node_type type = DOM_ELEMENT_NODE;
		if (dom_node_get_node_type(node, &type) == DOM_NO_ERR && type == DOM_ELEMENT_NODE) {
			name = serialize::tag_name_of(node);
		}
		serialize::add_children(out, node, name);
		if (name != nullptr) {
			dom_string_unref(name);
		}
	}
	if (out.has_failed) {
		out.release();
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	duk_push_lstring(ctx, out.data != nullptr ? out.data : "", out.length);
	out.release();
	return 1;
}
