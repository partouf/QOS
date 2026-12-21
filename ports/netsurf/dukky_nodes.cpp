/* NetSurf on QOS: the DOM's ParentNode and ChildNode operations (append,
 * prepend, before, after, replaceWith, remove) and the element-only
 * child and sibling getters, for the bindings of Element, Document,
 * DocumentFragment, CharacterData and DocumentType (additions to the .bnd files,
 * in ports/netsurf). Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. The arguments of the operations are on the value stack
 * from index 0 on: nodes, or anything else as the text of a text node. */
#include <stdbool.h>
#include <stdint.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "utils/log.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* A DOM error as a JavaScript one */
static duk_ret_t throw_dom(duk_context *ctx, dom_exception err)
{
	switch (err) {
	case DOM_HIERARCHY_REQUEST_ERR:
		return duk_error(ctx, DUK_ERR_ERROR, "HierarchyRequestError: the node can't be inserted there");
	case DOM_WRONG_DOCUMENT_ERR:
		return duk_error(ctx, DUK_ERR_ERROR, "WrongDocumentError: the node belongs to another document");
	case DOM_NOT_FOUND_ERR:
		return duk_error(ctx, DUK_ERR_ERROR, "NotFoundError: the node isn't a child of this one");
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
	return err == DOM_NO_ERR ? 0 : throw_dom(ctx, err);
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
	return err == DOM_NO_ERR ? 0 : throw_dom(ctx, err);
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
	return err == DOM_NO_ERR ? 0 : throw_dom(ctx, err);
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
