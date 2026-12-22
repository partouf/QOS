/* NetSurf on QOS: the DOM's ParentNode and ChildNode operations (append,
 * prepend, before, after, replaceWith, remove) and the element-only
 * child and sibling getters, for the bindings of Element, Document,
 * DocumentFragment, CharacterData and DocumentType (additions to the .bnd files,
 * in ports/netsurf). Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. The arguments of the operations are on the value stack
 * from index 0 on: nodes, or anything else as the text of a text node. */
#include <vector>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "utils/log.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* A DOM error as a JavaScript one: a DOMException with the name WebIDL
 * gives its code (dukky.h) */
duk_ret_t dukky_throw_dom_error(duk_context *ctx, dom_exception err)
{
	switch (err) {
	case DOM_INDEX_SIZE_ERR:
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "the index is out of range");
	case DOM_HIERARCHY_REQUEST_ERR:
		return dukky_throw_dom_exception(ctx, "HierarchyRequestError", "the node can't be inserted there");
	case DOM_WRONG_DOCUMENT_ERR:
		return dukky_throw_dom_exception(ctx, "WrongDocumentError", "the node belongs to another document");
	case DOM_INVALID_CHARACTER_ERR:
		return dukky_throw_dom_exception(ctx, "InvalidCharacterError", "the name has a character it can't have");
	case DOM_NO_MODIFICATION_ALLOWED_ERR:
		return dukky_throw_dom_exception(ctx, "NoModificationAllowedError", "the node can't be changed");
	case DOM_NOT_FOUND_ERR:
		return dukky_throw_dom_exception(ctx, "NotFoundError", "the node isn't a child of this one");
	case DOM_NOT_SUPPORTED_ERR:
		return dukky_throw_dom_exception(ctx, "NotSupportedError", "that isn't supported");
	case DOM_INUSE_ATTRIBUTE_ERR:
		return dukky_throw_dom_exception(ctx, "InUseAttributeError", "the attribute belongs to another element");
	case DOM_INVALID_STATE_ERR:
		return dukky_throw_dom_exception(ctx, "InvalidStateError", "the object isn't in a state for that");
	case DOM_SYNTAX_ERR:
		return dukky_throw_dom_exception(ctx, "SyntaxError", "the string doesn't parse");
	case DOM_INVALID_MODIFICATION_ERR:
		return dukky_throw_dom_exception(ctx, "InvalidModificationError", "that change isn't possible");
	case DOM_NAMESPACE_ERR:
		return dukky_throw_dom_exception(ctx, "NamespaceError", "the namespace doesn't fit the name");
	case DOM_INVALID_ACCESS_ERR:
		return dukky_throw_dom_exception(ctx, "InvalidAccessError", "the object doesn't support that");
	case DOM_TYPE_MISMATCH_ERR:
		return dukky_throw_dom_exception(ctx, "TypeMismatchError", "the type doesn't fit");
	case DOM_NO_MEM_ERR:
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	default:
		return duk_error(ctx, DUK_ERR_ERROR, "DOM error %d", (int)err);
	}
}

/* The document a node belongs to (the node itself if it is one); a reference */
static dom_document *document_of(dom_node *node)
{
	dom_node_type type;
	dom_document *document = NULL;
	if (dom_node_get_node_type(node, &type) == DOM_NO_ERR && type == DOM_DOCUMENT_NODE) {
		return (dom_document *)dom_node_ref(node);
	}
	if (dom_node_get_owner_document(node, &document) != DOM_NO_ERR) {
		return NULL;
	}
	return document;
}

/* The node of argument idx if it is a node, else NULL */
static dom_node *node_argument(duk_context *ctx, duk_idx_t idx)
{
	node_private_t *priv;
	if (!dukky_instanceof(ctx, idx, PROTO_NAME(NODE))) {
		return NULL;
	}
	duk_get_prop_string(ctx, idx, dukky_magic_string_private);
	priv = static_cast<node_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return priv != NULL ? priv->node : NULL;
}

/* A node's root (dukky.h) */
dom_node *dukky_node_root(dom_node *node)
{
	dom_node *root = static_cast<dom_node *>(dom_node_ref(node));
	dom_node *parent = NULL;
	while (dom_node_get_parent_node(root, &parent) == DOM_NO_ERR && parent != NULL) {
		dom_node_unref(root);
		root = parent;
	}
	return root;
}

/* Argument idx as a node (dukky.h): a TypeError if it isn't one; NULL
 * for null or undefined if is_nullable */
dom_node *dukky_require_node(duk_context *ctx, duk_idx_t idx, bool is_nullable, const char *method)
{
	if (is_nullable && (duk_is_null(ctx, idx) || duk_is_undefined(ctx, idx))) {
		return NULL;
	}
	dom_node *node = node_argument(ctx, idx);
	if (node == NULL) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "%s: argument %d is not a Node", method, (int)idx + 1);
	}
	return node;
}

/* Whether node is one of the arguments */
static bool is_argument(duk_context *ctx, duk_idx_t count, dom_node *node)
{
	for (duk_idx_t i = 0; i < count; i++) {
		if (node_argument(ctx, i) == node) {
			return true;
		}
	}
	return false;
}

/* Argument idx as a node: a node's own, else a new text node of its text;
 * a reference */
static dom_exception argument_as_node(duk_context *ctx, duk_idx_t idx, dom_document *document, dom_node **out)
{
	dom_node *node = node_argument(ctx, idx);
	duk_size_t length = 0;
	const char *text;
	dom_string *string;
	dom_text *text_node;
	dom_exception err;
	if (node != NULL) {
		*out = dom_node_ref(node);
		return DOM_NO_ERR;
	}
	text = duk_safe_to_lstring(ctx, idx, &length);
	err = dom_string_create((const uint8_t *)text, length, &string);
	if (err != DOM_NO_ERR) {
		return err;
	}
	err = dom_document_create_text_node(document, string, &text_node);
	dom_string_unref(string);
	*out = (dom_node *)text_node;
	return err;
}

/* The DOM's "convert nodes into a node": the count arguments as one node,
 * several in a new fragment; a reference, NULL with none */
static dom_exception convert_nodes(duk_context *ctx, duk_idx_t count, dom_node *context, dom_node **out)
{
	dom_document *document = document_of(context);
	dom_document_fragment *fragment = NULL;
	dom_exception err = DOM_NO_ERR;
	*out = NULL;
	if (document == NULL) {
		return DOM_HIERARCHY_REQUEST_ERR;
	}
	if (count == 1) {
		err = argument_as_node(ctx, 0, document, out);
	} else if (count > 1) {
		err = dom_document_create_document_fragment(document, &fragment);
		for (duk_idx_t i = 0; err == DOM_NO_ERR && i < count; i++) {
			dom_node *node = NULL;
			dom_node *spare = NULL;
			err = argument_as_node(ctx, i, document, &node);
			if (err == DOM_NO_ERR) {
				err = dom_node_append_child(fragment, node, &spare);
				dom_node_unref(node);
				if (spare != NULL) {
					dom_node_unref(spare);
				}
			}
		}
		if (err == DOM_NO_ERR) {
			*out = (dom_node *)fragment;
		} else if (fragment != NULL) {
			dom_node_unref(fragment);
		}
	}
	dom_node_unref(document);
	return err;
}

/* Inserts the arguments into parent before reference (NULL: at the end) */
static duk_ret_t insert_arguments(duk_context *ctx, dom_node *parent, dom_node *reference)
{
	dom_node *node = NULL;
	dom_node *spare = NULL;
	dom_exception err = convert_nodes(ctx, duk_get_top(ctx), parent, &node);
	if (err == DOM_NO_ERR && node != NULL) {
		err = dom_node_insert_before(parent, node, reference, &spare);
		dom_node_unref(node);
		if (spare != NULL) {
			dom_node_unref(spare);
		}
	}
	if (reference != NULL) {
		dom_node_unref(reference);
	}
	return err == DOM_NO_ERR ? 0 : dukky_throw_dom_error(ctx, err);
}

/* The first sibling of node in a direction that isn't an argument; a
 * reference, NULL if none */
static dom_node *sibling_not_argument(duk_context *ctx, dom_node *node, bool is_next)
{
	duk_idx_t count = duk_get_top(ctx);
	dom_node *sibling = NULL;
	if ((is_next ? dom_node_get_next_sibling(node, &sibling) : dom_node_get_previous_sibling(node, &sibling))
		!= DOM_NO_ERR) {
		return NULL;
	}
	while (sibling != NULL && is_argument(ctx, count, sibling)) {
		dom_node *further = NULL;
		dom_exception err = is_next ? dom_node_get_next_sibling(sibling, &further)
			: dom_node_get_previous_sibling(sibling, &further);
		dom_node_unref(sibling);
		sibling = err == DOM_NO_ERR ? further : NULL;
	}
	return sibling;
}

duk_ret_t dukky_parent_append(duk_context *ctx, dom_node *parent)
{
	return insert_arguments(ctx, parent, NULL);
}

duk_ret_t dukky_parent_prepend(duk_context *ctx, dom_node *parent)
{
	dom_node *first = NULL;
	if (dom_node_get_first_child(parent, &first) != DOM_NO_ERR) {
		first = NULL;
	}
	return insert_arguments(ctx, parent, first);
}

/* The DOM's replaceChildren: the arguments become parent's only children.
 * They are inserted first, which checks that they may be (nothing changes
 * if not), then the children from before go, but for the arguments. (No
 * error is thrown here: old_children must be gone first.) */
static dom_exception replace_children(duk_context *ctx, dom_node *parent)
{
	duk_idx_t count = duk_get_top(ctx);
	std::vector<dom_node *> old_children;
	dom_node *child = NULL;
	dom_exception err = dom_node_get_first_child(parent, &child);
	while (err == DOM_NO_ERR && child != NULL) {
		dom_node *next = NULL;
		old_children.push_back(child);
		err = dom_node_get_next_sibling(child, &next);
		child = next;
	}

	dom_node *node = NULL;
	if (err == DOM_NO_ERR) {
		err = convert_nodes(ctx, count, parent, &node);
	}
	if (err == DOM_NO_ERR && node != NULL) {
		dom_node *spare = NULL;
		err = dom_node_insert_before(parent, node, NULL, &spare);
		dom_node_unref(node);
		if (spare != NULL) {
			dom_node_unref(spare);
		}
	}
	for (dom_node *old_child : old_children) {
		if (err == DOM_NO_ERR && !is_argument(ctx, count, old_child)) {
			dom_node *removed = NULL;
			err = dom_node_remove_child(parent, old_child, &removed);
			if (removed != NULL) {
				dom_node_unref(removed);
			}
		}
		dom_node_unref(old_child);
	}
	return err;
}

duk_ret_t dukky_parent_replace_children(duk_context *ctx, dom_node *parent)
{
	dom_exception err = replace_children(ctx, parent);
	return err == DOM_NO_ERR ? 0 : dukky_throw_dom_error(ctx, err);
}

duk_ret_t dukky_child_before(duk_context *ctx, dom_node *child)
{
	dom_node *parent = NULL;
	dom_node *previous;
	dom_node *reference = NULL;
	duk_ret_t ret;
	if (dom_node_get_parent_node(child, &parent) != DOM_NO_ERR || parent == NULL) {
		return 0;
	}
	previous = sibling_not_argument(ctx, child, false);
	if (previous != NULL) {
		dom_node_get_next_sibling(previous, &reference);
		dom_node_unref(previous);
	} else {
		dom_node_get_first_child(parent, &reference);
	}
	ret = insert_arguments(ctx, parent, reference);
	dom_node_unref(parent);
	return ret;
}

duk_ret_t dukky_child_after(duk_context *ctx, dom_node *child)
{
	dom_node *parent = NULL;
	duk_ret_t ret;
	if (dom_node_get_parent_node(child, &parent) != DOM_NO_ERR || parent == NULL) {
		return 0;
	}
	ret = insert_arguments(ctx, parent, sibling_not_argument(ctx, child, true));
	dom_node_unref(parent);
	return ret;
}

duk_ret_t dukky_child_replace_with(duk_context *ctx, dom_node *child)
{
	dom_node *parent = NULL;
	dom_node *next;
	dom_node *node = NULL;
	dom_node *spare = NULL;
	dom_node *child_parent = NULL;
	dom_exception err;
	if (dom_node_get_parent_node(child, &parent) != DOM_NO_ERR || parent == NULL) {
		return 0;
	}
	next = sibling_not_argument(ctx, child, true);
	err = convert_nodes(ctx, duk_get_top(ctx), parent, &node);
	if (err == DOM_NO_ERR) {
		/* child may have been one of the arguments, and moved */
		if (dom_node_get_parent_node(child, &child_parent) == DOM_NO_ERR && child_parent == parent) {
			err = node != NULL ? dom_node_replace_child(parent, node, child, &spare)
				: dom_node_remove_child(parent, child, &spare);
		} else if (node != NULL) {
			err = dom_node_insert_before(parent, node, next, &spare);
		}
	}
	if (child_parent != NULL) {
		dom_node_unref(child_parent);
	}
	if (spare != NULL) {
		dom_node_unref(spare);
	}
	if (node != NULL) {
		dom_node_unref(node);
	}
	if (next != NULL) {
		dom_node_unref(next);
	}
	dom_node_unref(parent);
	return err == DOM_NO_ERR ? 0 : dukky_throw_dom_error(ctx, err);
}

duk_ret_t dukky_child_remove(duk_context *ctx, dom_node *child)
{
	dom_node *parent = NULL;
	dom_node *removed = NULL;
	dom_exception err;
	if (dom_node_get_parent_node(child, &parent) != DOM_NO_ERR || parent == NULL) {
		return 0;
	}
	err = dom_node_remove_child(parent, child, &removed);
	if (removed != NULL) {
		dom_node_unref(removed);
	}
	dom_node_unref(parent);
	return err == DOM_NO_ERR ? 0 : dukky_throw_dom_error(ctx, err);
}

/* The first element child from one end; a reference, NULL if none */
static dom_node *element_child(dom_node *parent, bool is_last)
{
	dom_node *node = NULL;
	if ((is_last ? dom_node_get_last_child(parent, &node) : dom_node_get_first_child(parent, &node))
		!= DOM_NO_ERR) {
		return NULL;
	}
	while (node != NULL) {
		dom_node_type type;
		dom_node *further = NULL;
		dom_exception err;
		if (dom_node_get_node_type(node, &type) == DOM_NO_ERR && type == DOM_ELEMENT_NODE) {
			return node;
		}
		err = is_last ? dom_node_get_previous_sibling(node, &further) : dom_node_get_next_sibling(node, &further);
		dom_node_unref(node);
		node = err == DOM_NO_ERR ? further : NULL;
	}
	return NULL;
}

/* The next element sibling in a direction; a reference, NULL if none */
static dom_node *element_sibling(dom_node *node, bool is_next)
{
	dom_node *sibling = NULL;
	if ((is_next ? dom_node_get_next_sibling(node, &sibling) : dom_node_get_previous_sibling(node, &sibling))
		!= DOM_NO_ERR) {
		return NULL;
	}
	while (sibling != NULL) {
		dom_node_type type;
		dom_node *further = NULL;
		dom_exception err;
		if (dom_node_get_node_type(sibling, &type) == DOM_NO_ERR && type == DOM_ELEMENT_NODE) {
			return sibling;
		}
		err = is_next ? dom_node_get_next_sibling(sibling, &further)
			: dom_node_get_previous_sibling(sibling, &further);
		dom_node_unref(sibling);
		sibling = err == DOM_NO_ERR ? further : NULL;
	}
	return NULL;
}

/* Pushes node (a reference, given up) or null */
static duk_ret_t push_node_or_null(duk_context *ctx, dom_node *node)
{
	if (node == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	dukky_push_node(ctx, node);
	dom_node_unref(node);
	return 1;
}

duk_ret_t dukky_push_first_element_child(duk_context *ctx, dom_node *parent)
{
	return push_node_or_null(ctx, element_child(parent, false));
}

duk_ret_t dukky_push_last_element_child(duk_context *ctx, dom_node *parent)
{
	return push_node_or_null(ctx, element_child(parent, true));
}

duk_ret_t dukky_push_child_element_count(duk_context *ctx, dom_node *parent)
{
	duk_uint_t count = 0;
	dom_node *node = element_child(parent, false);
	while (node != NULL) {
		dom_node *next = element_sibling(node, true);
		dom_node_unref(node);
		node = next;
		count++;
	}
	duk_push_uint(ctx, count);
	return 1;
}

duk_ret_t dukky_push_element_sibling(duk_context *ctx, dom_node *node, bool is_next)
{
	return push_node_or_null(ctx, element_sibling(node, is_next));
}

/* HTMLTemplateElement.content: the template's contents, a DocumentFragment
 * (the same each time, kept on the element's object). NetSurf's parser
 * puts a template's contents in as its children: they move into the
 * fragment when it is read. */
#define TEMPLATE_CONTENT_MAGIC MAGIC(TEMPLATE_CONTENT)
duk_ret_t dukky_template_content_push(duk_context *ctx, dom_node *element)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, TEMPLATE_CONTENT_MAGIC);
	if (!duk_is_object(ctx, -1)) {
		duk_pop(ctx);
		dom_document *document = nullptr;
		dom_document_fragment *fragment = nullptr;
		if (dom_node_get_owner_document(element, &document) != DOM_NO_ERR || document == nullptr) {
			return duk_error(ctx, DUK_ERR_ERROR, "the template has no document");
		}
		dom_exception err = dom_document_create_document_fragment(document, &fragment);
		dom_node_unref(document);
		if (err != DOM_NO_ERR || fragment == nullptr) {
			return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
		}
		dukky_push_node(ctx, reinterpret_cast<dom_node *>(fragment));
		dom_node_unref(fragment);
		duk_dup(ctx, -1);
		duk_put_prop_string(ctx, -3, TEMPLATE_CONTENT_MAGIC);
	}
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto priv = static_cast<node_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	if (priv != nullptr) {
		dom_node *child = nullptr;
		while (dom_node_get_first_child(element, &child) == DOM_NO_ERR && child != nullptr) {
			dom_node *moved = nullptr;
			dom_exception err = dom_node_append_child(priv->node, child, &moved);
			dom_node_unref(child);
			if (moved != nullptr) {
				dom_node_unref(moved);
			}
			if (err != DOM_NO_ERR) {
				break;
			}
		}
	}
	return 1;
}

/* insertAdjacentElement, insertAdjacentText (DOM Standard), insertAdjacentHTML
 * (DOM Parsing): where (at 0) as beforebegin, afterbegin, beforeend or
 * afterend (ASCII case-insensitive, else a SyntaxError); the nodes go in
 * in order */
namespace adjacent {

enum class Where { BEFORE_BEGIN, AFTER_BEGIN, BEFORE_END, AFTER_END, INVALID };

static Where where_of(const char *text, size_t length)
{
	static const struct {
		const char *name;
		Where where;
	} names[] = {
		{"beforebegin", Where::BEFORE_BEGIN},
		{"afterbegin", Where::AFTER_BEGIN},
		{"beforeend", Where::BEFORE_END},
		{"afterend", Where::AFTER_END},
	};
	for (const auto &name : names) {
		if (strlen(name.name) == length && strncasecmp(name.name, text, length) == 0) {
			return name.where;
		}
	}
	return Where::INVALID;
}

/* Where the nodes go: into parent before reference (NULL: at the end);
 * false when there's no parent (before or after an element without one) */
static bool place_of(dom_node *element, Where where, dom_node **parent, dom_node **reference)
{
	*parent = nullptr;
	*reference = nullptr;
	switch (where) {
	case Where::BEFORE_BEGIN:
		dom_node_get_parent_node(element, parent);
		*reference = *parent != nullptr ? dom_node_ref(element) : nullptr;
		break;
	case Where::AFTER_BEGIN:
		*parent = dom_node_ref(element);
		dom_node_get_first_child(element, reference);
		break;
	case Where::BEFORE_END:
		*parent = dom_node_ref(element);
		break;
	case Where::AFTER_END:
		dom_node_get_parent_node(element, parent);
		if (*parent != nullptr) {
			dom_node_get_next_sibling(element, reference);
		}
		break;
	case Where::INVALID:
		break;
	}
	return *parent != nullptr;
}

static dom_exception insert(dom_node *parent, dom_node *node, dom_node *reference)
{
	dom_node *inserted = nullptr;
	dom_exception err = dom_node_insert_before(parent, node, reference, &inserted);
	if (inserted != nullptr) {
		dom_node_unref(inserted);
	}
	return err;
}

static void release(dom_node *parent, dom_node *reference)
{
	if (parent != nullptr) {
		dom_node_unref(parent);
	}
	if (reference != nullptr) {
		dom_node_unref(reference);
	}
}

static bool is_document(dom_node *node)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	return node != nullptr && dom_node_get_node_type(node, &type) == DOM_NO_ERR && type == DOM_DOCUMENT_NODE;
}

}

duk_ret_t dukky_insert_adjacent(duk_context *ctx, dom_node *element, enum dukky_adjacent kind)
{
	duk_size_t length = 0;
	const char *where_text = duk_to_lstring(ctx, 0, &length);
	adjacent::Where where = adjacent::where_of(where_text, length);
	if (where == adjacent::Where::INVALID) {
		return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' is no position",
			duk_safe_to_string(ctx, 0));
	}
	dom_node *node = nullptr;
	if (kind == DUKKY_ADJACENT_ELEMENT) {
		duk_get_global_string(ctx, "Element");
		bool is_element = duk_is_object(ctx, 1) && duk_instanceof(ctx, 1, -1);
		duk_pop(ctx);
		if (!is_element) {
			return duk_error(ctx, DUK_ERR_TYPE_ERROR,
				"insertAdjacentElement: parameter 2 is not of type 'Element'");
		}
		duk_get_prop_string(ctx, 1, PRIVATE_MAGIC);
		auto priv = static_cast<node_private_t *>(duk_get_pointer(ctx, -1));
		duk_pop(ctx);
		node = priv != nullptr ? priv->node : nullptr;
	}

	dom_node *parent = nullptr;
	dom_node *reference = nullptr;
	bool has_place = adjacent::place_of(element, where, &parent, &reference);
	if (!has_place || (kind == DUKKY_ADJACENT_HTML && adjacent::is_document(parent) &&
				(where == adjacent::Where::BEFORE_BEGIN || where == adjacent::Where::AFTER_END))) {
		adjacent::release(parent, reference);
		if (kind == DUKKY_ADJACENT_HTML) {
			return duk_error(ctx, DUK_ERR_ERROR,
				"NoModificationAllowedError: there is no parent to insert into");
		}
		if (kind == DUKKY_ADJACENT_ELEMENT) {
			duk_push_null(ctx);
			return 1;
		}
		return 0;
	}

	dom_exception err = DOM_NO_ERR;
	if (kind == DUKKY_ADJACENT_ELEMENT) {
		err = adjacent::insert(parent, node, reference);
	} else {
		dom_document *document = nullptr;
		if (dom_node_get_owner_document(element, &document) != DOM_NO_ERR || document == nullptr) {
			adjacent::release(parent, reference);
			return duk_error(ctx, DUK_ERR_ERROR, "the element has no document");
		}
		duk_size_t data_length = 0;
		const char *data = duk_to_lstring(ctx, 1, &data_length);
		dom_string *text = nullptr;
		if (dom_string_create(reinterpret_cast<const uint8_t *>(data), data_length, &text) != DOM_NO_ERR) {
			dom_node_unref(document);
			adjacent::release(parent, reference);
			return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
		}
		if (kind == DUKKY_ADJACENT_TEXT) {
			dom_text *text_node = nullptr;
			err = dom_document_create_text_node(document, text, &text_node);
			if (err == DOM_NO_ERR && text_node != nullptr) {
				err = adjacent::insert(parent, reinterpret_cast<dom_node *>(text_node), reference);
				dom_node_unref(text_node);
			}
		} else {
			/* parsed through a holder element's innerHTML */
			dom_string *div = nullptr;
			dom_element *holder = nullptr;
			err = dom_string_create(reinterpret_cast<const uint8_t *>("div"), 3, &div);
			if (err == DOM_NO_ERR) {
				err = dom_document_create_element(document, div, &holder);
				dom_string_unref(div);
			}
			if (err == DOM_NO_ERR && holder != nullptr) {
				dukky_push_node(ctx, reinterpret_cast<dom_node *>(holder));
				duk_dup(ctx, 1);
				duk_put_prop_string(ctx, -2, "innerHTML");
				duk_pop(ctx);
				dom_node *child = nullptr;
				while (err == DOM_NO_ERR && dom_node_get_first_child(holder, &child) == DOM_NO_ERR &&
						child != nullptr) {
					err = adjacent::insert(parent, child, reference);
					dom_node_unref(child);
					child = nullptr;
				}
				dom_node_unref(holder);
			}
		}
		dom_string_unref(text);
		dom_node_unref(document);
	}
	adjacent::release(parent, reference);
	if (err == DOM_HIERARCHY_REQUEST_ERR) {
		return duk_error(ctx, DUK_ERR_ERROR, "HierarchyRequestError: the node can't go there");
	}
	if (kind == DUKKY_ADJACENT_ELEMENT) {
		duk_dup(ctx, 1);
		return 1;
	}
	return 0;
}
