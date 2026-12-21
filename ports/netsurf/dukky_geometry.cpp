/* NetSurf on QOS: element and window geometry (CSSOM View): offsetWidth
 * and the other offset, client and scroll sizes, getBoundingClientRect and
 * getClientRects (DOMRect, made here), the window's innerWidth, scrollX,
 * scrollTo and the like. Read from the laid-out boxes, after a pending
 * rebuild of the box tree (html_flush_rebox); an element without a box
 * (display: none, or before the page is laid out) has 0 sizes and no
 * rects. An inline's rect spans all its line pieces (one rect, not one a
 * line). Copied to content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "netsurf/mouse.h"
#include "desktop/scrollbar.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/private.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

namespace geometry {

/* The page of the global object, or NULL */
static html_content *page_of(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto window = static_cast<window_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	return window != nullptr ? window->htmlc : nullptr;
}

/* A rectangle in document coordinates */
struct Rect {
	int x0, y0, x1, y1;
};

/* The page, laid out as the DOM says now, or NULL */
static html_content *laid_out_page(duk_context *ctx)
{
	html_content *page = page_of(ctx);
	if (page == nullptr) {
		return nullptr;
	}
	html_flush_rebox(page);
	return page->layout != nullptr && page->had_initial_layout ? page : nullptr;
}

/* The element's box, when the page is laid out */
static struct box *box_of(duk_context *ctx, dom_node *node)
{
	return laid_out_page(ctx) != nullptr ? box_for_node(node) : nullptr;
}

static bool is_non_replaced_inline(const struct box *box)
{
	return box->type == BOX_INLINE && box->object == nullptr && !(box->flags & IS_REPLACED);
}

/* The border box of a box, in document coordinates */
static Rect border_box(struct box *box)
{
	int x = 0, y = 0;
	box_coords(box, &x, &y);
	Rect r;
	r.x0 = x - box->border[LEFT].width;
	r.y0 = y - box->border[TOP].width;
	r.x1 = x + box->padding[LEFT] + box->width + box->padding[RIGHT] + box->border[RIGHT].width;
	r.y1 = y + box->padding[TOP] + box->height + box->padding[BOTTOM] + box->border[BOTTOM].width;
	return r;
}

/* An element's border rect: an inline's spans its pieces up to its end */
static Rect element_rect(struct box *box)
{
	Rect r = border_box(box);
	if (is_non_replaced_inline(box) && box->inline_end != nullptr) {
		for (struct box *b = box->next; b != nullptr; b = b->next) {
			if (b->type != BOX_FLOAT_LEFT && b->type != BOX_FLOAT_RIGHT) {
				Rect piece = border_box(b);
				if (piece.x0 < r.x0) r.x0 = piece.x0;
				if (piece.y0 < r.y0) r.y0 = piece.y0;
				if (piece.x1 > r.x1) r.x1 = piece.x1;
				if (piece.y1 > r.y1) r.y1 = piece.y1;
			}
			if (b == box->inline_end) {
				break;
			}
		}
	}
	return r;
}

/* Whether the box, or one it is in, is position: fixed (its rect is in the
 * viewport already) */
static bool is_fixed(struct box *box)
{
	for (; box != nullptr; box = box->parent) {
		if (box->style != nullptr && css_computed_position(box->style) == CSS_POSITION_FIXED) {
			return true;
		}
	}
	return false;
}

/* The element is the root (html) element */
static bool is_root(dom_node *node)
{
	dom_node *parent = nullptr;
	dom_node_type type = DOM_ELEMENT_NODE;
	bool root = dom_node_get_parent_node(node, &parent) == DOM_NO_ERR && parent != nullptr &&
		dom_node_get_node_type(parent, &type) == DOM_NO_ERR && type == DOM_DOCUMENT_NODE;
	if (parent != nullptr) {
		dom_node_unref(parent);
	}
	return root;
}

static bool has_tag(dom_node *node, dom_html_element_type tag)
{
	dom_html_element_type type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	dom_node_type node_type = DOM_ELEMENT_NODE;
	return dom_node_get_node_type(node, &node_type) == DOM_NO_ERR && node_type == DOM_ELEMENT_NODE &&
		dom_html_element_get_tag_type(reinterpret_cast<dom_html_element *>(node), &type) == DOM_NO_ERR &&
		type == tag;
}

static uint8_t position_of(struct box *box)
{
	return box != nullptr && box->style != nullptr ? css_computed_position(box->style) : CSS_POSITION_STATIC;
}

/* The offsetParent (a reference), or NULL */
static dom_node *offset_parent(duk_context *ctx, dom_node *node)
{
	struct box *box = box_of(ctx, node);
	if (box == nullptr || is_root(node) || has_tag(node, DOM_HTML_ELEMENT_TYPE_BODY) ||
			position_of(box) == CSS_POSITION_FIXED) {
		return nullptr;
	}
	bool positioned = position_of(box) != CSS_POSITION_STATIC;
	dom_node *at = nullptr;
	dom_node_get_parent_node(node, &at);
	while (at != nullptr) {
		dom_node_type type = DOM_ELEMENT_NODE;
		if (dom_node_get_node_type(at, &type) != DOM_NO_ERR || type != DOM_ELEMENT_NODE) {
			dom_node_unref(at);
			return nullptr;
		}
		struct box *at_box = box_for_node(at);
		if (position_of(at_box) != CSS_POSITION_STATIC || has_tag(at, DOM_HTML_ELEMENT_TYPE_BODY) ||
				(!positioned && (has_tag(at, DOM_HTML_ELEMENT_TYPE_TD) ||
						has_tag(at, DOM_HTML_ELEMENT_TYPE_TH) ||
						has_tag(at, DOM_HTML_ELEMENT_TYPE_TABLE)))) {
			return at;
		}
		dom_node *up = nullptr;
		dom_node_get_parent_node(at, &up);
		dom_node_unref(at);
		at = up;
	}
	return nullptr;
}

/* -- DOMRect ----------------------------------------------------------- */

/* new DOMRect(x, y, width, height): the object is made here, with
 * DOMRect.prototype (not a subclass's) */
static duk_ret_t rect_construct(duk_context *ctx)
{
	static const char *const names[] = {"x", "y", "width", "height"};
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "DOMRect: use new");
	}
	duk_idx_t count = duk_get_top(ctx);
	double values[4];
	for (duk_idx_t i = 0; i < 4; i++) {
		values[i] = i < count && !duk_is_undefined(ctx, i) ? duk_to_number(ctx, i) : 0;
	}
	duk_push_object(ctx);
	duk_get_global_string(ctx, "DOMRect");
	duk_get_prop_string(ctx, -1, "prototype");
	duk_set_prototype(ctx, -3);
	duk_pop(ctx);
	for (int i = 0; i < 4; i++) {
		duk_push_number(ctx, values[i]);
		duk_put_prop_string(ctx, -2, names[i]);
	}
	return 1;
}

static double prop_number(duk_context *ctx, const char *name)
{
	duk_get_prop_string(ctx, -1, name);
	double value = duk_to_number(ctx, -1);
	duk_pop(ctx);
	return value;
}

/* top, right, bottom, left: from x, y, width, height (CSS Geometry) */
static duk_ret_t rect_side(duk_context *ctx, int side)
{
	duk_push_this(ctx);
	double x = prop_number(ctx, "x"), y = prop_number(ctx, "y");
	double w = prop_number(ctx, "width"), h = prop_number(ctx, "height");
	double value = 0;
	switch (side) {
	case 0: value = y < y + h ? y : y + h; break;
	case 1: value = x > x + w ? x : x + w; break;
	case 2: value = y > y + h ? y : y + h; break;
	default: value = x < x + w ? x : x + w; break;
	}
	duk_push_number(ctx, value);
	return 1;
}
static duk_ret_t rect_top(duk_context *ctx) { return rect_side(ctx, 0); }
static duk_ret_t rect_right(duk_context *ctx) { return rect_side(ctx, 1); }
static duk_ret_t rect_bottom(duk_context *ctx) { return rect_side(ctx, 2); }
static duk_ret_t rect_left(duk_context *ctx) { return rect_side(ctx, 3); }

static duk_ret_t rect_to_json(duk_context *ctx)
{
	static const char *const names[] = {"x", "y", "width", "height", "top", "right", "bottom", "left"};
	duk_push_this(ctx);
	duk_push_object(ctx);
	for (const char *name : names) {
		duk_get_prop_string(ctx, -2, name);
		duk_put_prop_string(ctx, -2, name);
	}
	return 1;
}

/* Pushes new DOMRect(x, y, width, height) */
static void push_rect(duk_context *ctx, double x, double y, double width, double height)
{
	duk_get_global_string(ctx, "DOMRect");
	duk_push_number(ctx, x);
	duk_push_number(ctx, y);
	duk_push_number(ctx, width);
	duk_push_number(ctx, height);
	duk_new(ctx, 4);
}

/* Pushes the element's rect in viewport coordinates (zeros without a box) */
static bool push_client_rect(duk_context *ctx, dom_node *node)
{
	html_content *page = laid_out_page(ctx);
	struct box *box = page != nullptr ? box_for_node(node) : nullptr;
	if (box == nullptr) {
		push_rect(ctx, 0, 0, 0, 0);
		return false;
	}
	Rect r = element_rect(box);
	int sx = 0, sy = 0;
	if (!is_fixed(box)) {
		html_get_scroll(page, &sx, &sy);
	}
	push_rect(ctx, r.x0 - sx, r.y0 - sy, r.x1 - r.x0, r.y1 - r.y0);
	return true;
}

}

/* The element's geometry attribute */
duk_ret_t dukky_geometry_push(duk_context *ctx, struct dom_node *node, enum dukky_geometry which)
{
	using namespace geometry;
	html_content *page = laid_out_page(ctx);
	struct box *box = page != nullptr ? box_for_node(node) : nullptr;
	double value = 0;

	if (which == DUKKY_OFFSET_PARENT) {
		dom_node *parent = offset_parent(ctx, node);
		if (parent == nullptr) {
			duk_push_null(ctx);
		} else {
			dukky_push_node(ctx, parent);
			dom_node_unref(parent);
		}
		return 1;
	}
	bool root = is_root(node);
	if (box != nullptr) {
		Rect r = element_rect(box);
		switch (which) {
		case DUKKY_OFFSET_WIDTH:
			value = r.x1 - r.x0;
			break;
		case DUKKY_OFFSET_HEIGHT:
			value = r.y1 - r.y0;
			break;
		case DUKKY_OFFSET_TOP:
		case DUKKY_OFFSET_LEFT: {
			dom_node *parent = offset_parent(ctx, node);
			int px = 0, py = 0;
			if (parent != nullptr && !has_tag(parent, DOM_HTML_ELEMENT_TYPE_BODY)) {
				struct box *parent_box = box_for_node(parent);
				if (parent_box != nullptr) {
					box_coords(parent_box, &px, &py);
				}
			}
			if (parent != nullptr) {
				dom_node_unref(parent);
			}
			value = which == DUKKY_OFFSET_TOP ? r.y0 - py : r.x0 - px;
			break;
		}
		case DUKKY_CLIENT_TOP:
			value = is_non_replaced_inline(box) ? 0 : box->border[TOP].width;
			break;
		case DUKKY_CLIENT_LEFT:
			value = is_non_replaced_inline(box) ? 0 : box->border[LEFT].width;
			break;
		case DUKKY_CLIENT_WIDTH:
			value = root ? page->base.available_width
				: is_non_replaced_inline(box) ? 0
				: box->padding[LEFT] + box->width + box->padding[RIGHT];
			break;
		case DUKKY_CLIENT_HEIGHT:
			value = root ? page->base.available_height
				: is_non_replaced_inline(box) ? 0
				: box->padding[TOP] + box->height + box->padding[BOTTOM];
			break;
		case DUKKY_SCROLL_WIDTH:
		case DUKKY_SCROLL_HEIGHT: {
			bool wide = which == DUKKY_SCROLL_WIDTH;
			int padding = wide ? box->padding[LEFT] + box->width + box->padding[RIGHT]
					   : box->padding[TOP] + box->height + box->padding[BOTTOM];
			int content = wide ? box->descendant_x1 : box->descendant_y1;
			value = padding > content ? padding : content;
			if (root) {
				/* at least the viewport */
				int viewport = wide ? page->base.available_width : page->base.available_height;
				if (value < viewport) {
					value = viewport;
				}
			}
			break;
		}
		case DUKKY_SCROLL_TOP:
		case DUKKY_SCROLL_LEFT: {
			bool top = which == DUKKY_SCROLL_TOP;
			if (root) {
				int sx = 0, sy = 0;
				html_get_scroll(page, &sx, &sy);
				value = top ? sy : sx;
			} else {
				struct scrollbar *bar = top ? box->scroll_y : box->scroll_x;
				value = bar != nullptr ? scrollbar_get_offset(bar) : 0;
			}
			break;
		}
		default:
			break;
		}
	}
	duk_push_number(ctx, value);
	return 1;
}

/* scrollTop and scrollLeft's setters */
duk_ret_t dukky_geometry_set_scroll(duk_context *ctx, struct dom_node *node, bool top)
{
	using namespace geometry;
	int value = duk_to_int(ctx, 0);
	html_content *page = laid_out_page(ctx);
	struct box *box = page != nullptr ? box_for_node(node) : nullptr;
	if (box == nullptr) {
		return 0;
	}
	if (is_root(node)) {
		int sx = 0, sy = 0;
		html_get_scroll(page, &sx, &sy);
		html_set_scroll(page, top ? sx : value, top ? value : sy);
		return 0;
	}
	struct scrollbar *bar = top ? box->scroll_y : box->scroll_x;
	if (bar != nullptr) {
		scrollbar_set(bar, value < 0 ? 0 : value, false);
	}
	return 0;
}

/* getBoundingClientRect (a DOMRect), getClientRects (a list of them) */
duk_ret_t dukky_geometry_rects(duk_context *ctx, struct dom_node *node, bool bounding)
{
	if (bounding) {
		geometry::push_client_rect(ctx, node);
		return 1;
	}
	duk_push_array(ctx);
	if (geometry::push_client_rect(ctx, node)) {
		duk_put_prop_index(ctx, -2, 0);
	} else {
		duk_pop(ctx);
	}
	return 1;
}

/* The window's geometry attributes */
duk_ret_t dukky_window_geometry(duk_context *ctx, enum dukky_window_geometry which)
{
	html_content *page = geometry::page_of(ctx);
	double value = 0;
	if (page != nullptr) {
		int sx = 0, sy = 0;
		switch (which) {
		case DUKKY_INNER_WIDTH:
			html_get_dimensions(page);
			value = page->base.available_width;
			break;
		case DUKKY_INNER_HEIGHT:
			html_get_dimensions(page);
			value = page->base.available_height;
			break;
		case DUKKY_SCROLL_X:
			html_get_scroll(page, &sx, &sy);
			value = sx;
			break;
		case DUKKY_SCROLL_Y:
			html_get_scroll(page, &sx, &sy);
			value = sy;
			break;
		case DUKKY_DEVICE_PIXEL_RATIO:
			value = 1;
			break;
		}
	}
	duk_push_number(ctx, value);
	return 1;
}

/* scrollTo(x, y), scrollBy(x, y) */
duk_ret_t dukky_window_scroll(duk_context *ctx, bool by)
{
	html_content *page = geometry::page_of(ctx);
	if (page == nullptr) {
		return 0;
	}
	int x = duk_to_int(ctx, 0);
	int y = duk_to_int(ctx, 1);
	if (by) {
		int sx = 0, sy = 0;
		html_get_scroll(page, &sx, &sy);
		x += sx;
		y += sy;
	}
	html_set_scroll(page, x, y);
	return 0;
}

/* DOMRect, on the global object */
void dukky_geometry_install(duk_context *ctx)
{
	using namespace geometry;
	/* (a C function has no prototype of its own: it is made here) */
	duk_push_c_function(ctx, rect_construct, DUK_VARARGS);
	duk_push_object(ctx);
	static const struct {
		const char *name;
		duk_c_function getter;
	} sides[] = {
		{"top", rect_top}, {"right", rect_right}, {"bottom", rect_bottom}, {"left", rect_left},
	};
	for (const auto &side : sides) {
		duk_push_string(ctx, side.name);
		duk_push_c_function(ctx, side.getter, 0);
		duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
			DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	}
	duk_push_c_function(ctx, rect_to_json, 0);
	duk_put_prop_string(ctx, -2, "toJSON");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "DOMRect");
}
