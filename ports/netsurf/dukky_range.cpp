/* NetSurf on QOS: DOM Range (DOM Standard, "Interface Range"): new Range(),
 * document.createRange(), its boundary points (setStart, setEnd, the
 * before/after forms, collapse, selectNode, selectNodeContents), the
 * attributes, cloneRange, toString, and its rects (CSSOM View:
 * getClientRects, getBoundingClientRect) from the laid-out text boxes: a
 * rect for each piece of a text box in the range, its x measured with the
 * box's font. Not a live range: boundary points don't follow changes to
 * the tree (their offsets are clamped when read). Not here: the methods
 * that change the tree (deleteContents, extractContents, insertNode,
 * surroundContents, cloneContents), comparing (compareBoundaryPoints,
 * isPointInRange), rects of elements without text. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "netsurf/mouse.h"
#include "netsurf/layout.h"
#include "netsurf/plot_style.h"
#include "desktop/scrollbar.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/private.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

/* On a Range: its boundary points' nodes (objects) and offsets */
#define START_NODE MAGIC(RANGE_START_NODE)
#define START_OFFSET MAGIC(RANGE_START_OFFSET)
#define END_NODE MAGIC(RANGE_END_NODE)
#define END_OFFSET MAGIC(RANGE_END_OFFSET)
/* The Range prototype, kept by the global object */
#define RANGE_PROTOTYPE MAGIC(RANGE_PROTOTYPE)

namespace range {

/* A node, referenced (released by the destructor) */
class Node {
public:
	explicit Node(dom_node *node = nullptr) : node_(node) {}
	Node(const Node &) = delete;
	Node &operator=(const Node &) = delete;
	Node(Node &&other) : node_(other.node_) { other.node_ = nullptr; }
	Node &operator=(Node &&other)
	{
		if (this != &other) {
			release();
			node_ = other.node_;
			other.node_ = nullptr;
		}
		return *this;
	}
	~Node() { release(); }

	dom_node *get() const { return node_; }
	explicit operator bool() const { return node_ != nullptr; }

private:
	void release()
	{
		if (node_ != nullptr) {
			dom_node_unref(node_);
		}
		node_ = nullptr;
	}
	dom_node *node_;
};

static Node parent_of(dom_node *node)
{
	dom_node *parent = nullptr;
	dom_node_get_parent_node(node, &parent);
	return Node(parent);
}

static Node first_child_of(dom_node *node)
{
	dom_node *child = nullptr;
	dom_node_get_first_child(node, &child);
	return Node(child);
}

static Node next_sibling_of(dom_node *node)
{
	dom_node *sibling = nullptr;
	dom_node_get_next_sibling(node, &sibling);
	return Node(sibling);
}

static dom_node_type type_of(dom_node *node)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	dom_node_get_node_type(node, &type);
	return type;
}

static bool has_data(dom_node *node)
{
	dom_node_type type = type_of(node);
	return type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE || type == DOM_COMMENT_NODE ||
		type == DOM_PROCESSING_INSTRUCTION_NODE;
}

/* A character data node's data (UTF-8) */
static std::string data_of(dom_node *node)
{
	dom_string *data = nullptr;
	if (dom_characterdata_get_data(reinterpret_cast<dom_characterdata *>(node), &data) != DOM_NO_ERR ||
			data == nullptr) {
		return std::string();
	}
	std::string text(dom_string_data(data), dom_string_byte_length(data));
	dom_string_unref(data);
	return text;
}

/* The length of UTF-8 text in UTF-16 code units (the DOM's offsets) */
static uint32_t utf16_length(const std::string &text)
{
	uint32_t length = 0;
	for (unsigned char c : text) {
		if ((c & 0xc0) != 0x80) {
			length += c >= 0xf0 ? 2 : 1;
		}
	}
	return length;
}

/* The byte offset in UTF-8 text of a UTF-16 offset */
static size_t utf8_offset(const std::string &text, uint32_t offset)
{
	uint32_t units = 0;
	size_t i = 0;
	while (i < text.size() && units < offset) {
		unsigned char c = static_cast<unsigned char>(text[i]);
		units += c >= 0xf0 ? 2 : 1;
		i++;
		while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80) {
			i++;
		}
	}
	return i;
}

/* A node's length (DOM): its data's for character data, else its
 * children's number */
static uint32_t length_of(dom_node *node)
{
	if (has_data(node)) {
		return utf16_length(data_of(node));
	}
	uint32_t count = 0;
	for (Node child = first_child_of(node); child; child = next_sibling_of(child.get())) {
		count++;
	}
	return count;
}

/* A node's index among its siblings */
static uint32_t index_of(dom_node *node)
{
	uint32_t index = 0;
	dom_node *at = node;
	dom_node_ref(at);
	for (;;) {
		dom_node *previous = nullptr;
		dom_node_get_previous_sibling(at, &previous);
		dom_node_unref(at);
		if (previous == nullptr) {
			return index;
		}
		at = previous;
		index++;
	}
}

/* A node's ancestors and itself, from the root */
static std::vector<Node> path_of(dom_node *node)
{
	std::vector<Node> path;
	dom_node_ref(node);
	path.emplace_back(node);
	for (;;) {
		Node parent = parent_of(path.back().get());
		if (!parent) {
			break;
		}
		path.push_back(std::move(parent));
	}
	std::vector<Node> from_root;
	for (auto i = path.rbegin(); i != path.rend(); ++i) {
		from_root.push_back(std::move(*i));
	}
	return from_root;
}

/* A boundary point */
struct Point {
	dom_node *node;
	uint32_t offset;
};

/* The position of boundary point a relative to b (DOM): -1 before, 0
 * equal, 1 after; 2 if their roots differ */
static int compare(Point a, Point b)
{
	if (a.node == b.node) {
		return a.offset < b.offset ? -1 : a.offset > b.offset ? 1 : 0;
	}
	std::vector<Node> path_a = path_of(a.node);
	std::vector<Node> path_b = path_of(b.node);
	if (path_a.front().get() != path_b.front().get()) {
		return 2;
	}
	size_t common = 0;
	while (common + 1 < path_a.size() && common + 1 < path_b.size() &&
			path_a[common + 1].get() == path_b[common + 1].get()) {
		common++;
	}
	if (common + 1 == path_a.size()) {
		/* a's node contains b's: b is in a's child at index_of */
		return index_of(path_b[common + 1].get()) < a.offset ? 1 : -1;
	}
	if (common + 1 == path_b.size()) {
		return index_of(path_a[common + 1].get()) < b.offset ? -1 : 1;
	}
	return index_of(path_a[common + 1].get()) < index_of(path_b[common + 1].get()) ? -1 : 1;
}

/* The node after node in tree order, not into node's children if
 * is_skipping_children; within root */
static Node following(dom_node *node, dom_node *root, bool is_skipping_children)
{
	if (!is_skipping_children) {
		Node child = first_child_of(node);
		if (child) {
			return child;
		}
	}
	dom_node_ref(node);
	Node at(node);
	while (at && at.get() != root) {
		Node sibling = next_sibling_of(at.get());
		if (sibling) {
			return sibling;
		}
		at = parent_of(at.get());
	}
	return Node();
}

/* The range of this (a Range): its boundary points (the nodes not
 * referenced: held by the object) */
struct Bounds {
	Point start;
	Point end;
};

static dom_node *node_property(duk_context *ctx, duk_idx_t object, const char *name)
{
	duk_get_prop_string(ctx, object, name);
	dom_node *node = dukky_require_node(ctx, -1, true, "Range");
	duk_pop(ctx);
	return node;
}

static uint32_t offset_property(duk_context *ctx, duk_idx_t object, const char *name)
{
	duk_get_prop_string(ctx, object, name);
	uint32_t offset = duk_to_uint32(ctx, -1);
	duk_pop(ctx);
	return offset;
}

/* This Range's bounds, the offsets clamped to the nodes' lengths now */
static Bounds bounds_of_this(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, START_NODE);
	bool is_range = !duk_is_undefined(ctx, -1);
	duk_pop(ctx);
	if (!is_range) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "Range: not a Range");
	}
	Bounds bounds;
	bounds.start.node = node_property(ctx, -1, START_NODE);
	bounds.start.offset = offset_property(ctx, -1, START_OFFSET);
	bounds.end.node = node_property(ctx, -1, END_NODE);
	bounds.end.offset = offset_property(ctx, -1, END_OFFSET);
	duk_pop(ctx);
	uint32_t length = length_of(bounds.start.node);
	if (bounds.start.offset > length) {
		bounds.start.offset = length;
	}
	length = length_of(bounds.end.node);
	if (bounds.end.offset > length) {
		bounds.end.offset = length;
	}
	return bounds;
}

/* Sets this Range's start (is_start) or end to the node at node_idx (a JS
 * object) and offset, the other point moved to it if they'd cross or their
 * roots differ (DOM, "set the start or end") */
static void set_point(duk_context *ctx, bool is_start, duk_idx_t node_idx, uint32_t offset)
{
	node_idx = duk_normalize_index(ctx, node_idx);
	dom_node *node = dukky_require_node(ctx, node_idx, false, is_start ? "setStart" : "setEnd");
	if (type_of(node) == DOM_DOCUMENT_TYPE_NODE) {
		dukky_throw_dom_exception(ctx, "InvalidNodeTypeError", "a Range can't have its boundary there");
	}
	if (offset > length_of(node)) {
		dukky_throw_dom_error(ctx, DOM_INDEX_SIZE_ERR);
	}
	Bounds bounds = bounds_of_this(ctx);
	Point point = { node, offset };
	int position = compare(point, is_start ? bounds.end : bounds.start);
	bool is_moving_other = position == 2 || (is_start ? position > 0 : position < 0);
	duk_push_this(ctx);
	duk_dup(ctx, node_idx);
	duk_put_prop_string(ctx, -2, is_start ? START_NODE : END_NODE);
	duk_push_uint(ctx, offset);
	duk_put_prop_string(ctx, -2, is_start ? START_OFFSET : END_OFFSET);
	if (is_moving_other) {
		duk_dup(ctx, node_idx);
		duk_put_prop_string(ctx, -2, is_start ? END_NODE : START_NODE);
		duk_push_uint(ctx, offset);
		duk_put_prop_string(ctx, -2, is_start ? END_OFFSET : START_OFFSET);
	}
	duk_pop(ctx);
}

/* Sets the point before (is_after false) or after node at node_idx */
static void set_point_by_node(duk_context *ctx, bool is_start, duk_idx_t node_idx, bool is_after)
{
	dom_node *node = dukky_require_node(ctx, node_idx, false, "Range");
	Node parent = parent_of(node);
	if (!parent) {
		dukky_throw_dom_exception(ctx, "InvalidNodeTypeError", "a Range can't have its boundary there");
	}
	uint32_t index = index_of(node) + (is_after ? 1 : 0);
	dukky_push_node(ctx, parent.get());
	set_point(ctx, is_start, -1, index);
	duk_pop(ctx);
}

/* Makes a Range of the document object at document_idx, collapsed at its
 * start */
static void push_range(duk_context *ctx, duk_idx_t document_idx)
{
	document_idx = duk_normalize_index(ctx, document_idx);
	duk_push_object(ctx);
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, RANGE_PROTOTYPE);
	duk_remove(ctx, -2);
	duk_set_prototype(ctx, -2);
	duk_dup(ctx, document_idx);
	duk_put_prop_string(ctx, -2, START_NODE);
	duk_push_uint(ctx, 0);
	duk_put_prop_string(ctx, -2, START_OFFSET);
	duk_dup(ctx, document_idx);
	duk_put_prop_string(ctx, -2, END_NODE);
	duk_push_uint(ctx, 0);
	duk_put_prop_string(ctx, -2, END_OFFSET);
}

static duk_ret_t range_construct(duk_context *ctx)
{
	if (!duk_is_constructor_call(ctx)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "Range: use new");
	}
	duk_get_global_string(ctx, "document");
	push_range(ctx, -1);
	return 1;
}

/* The attributes */
static duk_ret_t start_container(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, START_NODE);
	return 1;
}

static duk_ret_t end_container(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, END_NODE);
	return 1;
}

static duk_ret_t start_offset(duk_context *ctx)
{
	duk_push_uint(ctx, bounds_of_this(ctx).start.offset);
	return 1;
}

static duk_ret_t end_offset(duk_context *ctx)
{
	duk_push_uint(ctx, bounds_of_this(ctx).end.offset);
	return 1;
}

static duk_ret_t collapsed(duk_context *ctx)
{
	Bounds bounds = bounds_of_this(ctx);
	duk_push_boolean(ctx, compare(bounds.start, bounds.end) == 0);
	return 1;
}

static duk_ret_t common_ancestor_container(duk_context *ctx)
{
	Bounds bounds = bounds_of_this(ctx);
	std::vector<Node> path_a = path_of(bounds.start.node);
	std::vector<Node> path_b = path_of(bounds.end.node);
	size_t common = 0;
	while (common + 1 < path_a.size() && common + 1 < path_b.size() &&
			path_a[common + 1].get() == path_b[common + 1].get()) {
		common++;
	}
	dukky_push_node(ctx, path_a[common].get());
	return 1;
}

/* The methods */
static duk_ret_t set_start(duk_context *ctx)
{
	set_point(ctx, true, 0, duk_to_uint32(ctx, 1));
	return 0;
}

static duk_ret_t set_end(duk_context *ctx)
{
	set_point(ctx, false, 0, duk_to_uint32(ctx, 1));
	return 0;
}

static duk_ret_t set_start_before(duk_context *ctx)
{
	set_point_by_node(ctx, true, 0, false);
	return 0;
}

static duk_ret_t set_start_after(duk_context *ctx)
{
	set_point_by_node(ctx, true, 0, true);
	return 0;
}

static duk_ret_t set_end_before(duk_context *ctx)
{
	set_point_by_node(ctx, false, 0, false);
	return 0;
}

static duk_ret_t set_end_after(duk_context *ctx)
{
	set_point_by_node(ctx, false, 0, true);
	return 0;
}

static duk_ret_t collapse(duk_context *ctx)
{
	bool is_to_start = duk_to_boolean(ctx, 0);
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, is_to_start ? START_NODE : END_NODE);
	duk_put_prop_string(ctx, -2, is_to_start ? END_NODE : START_NODE);
	duk_get_prop_string(ctx, -1, is_to_start ? START_OFFSET : END_OFFSET);
	duk_put_prop_string(ctx, -2, is_to_start ? END_OFFSET : START_OFFSET);
	return 0;
}

static duk_ret_t select_node(duk_context *ctx)
{
	set_point_by_node(ctx, true, 0, false);
	set_point_by_node(ctx, false, 0, true);
	return 0;
}

static duk_ret_t select_node_contents(duk_context *ctx)
{
	dom_node *node = dukky_require_node(ctx, 0, false, "selectNodeContents");
	if (type_of(node) == DOM_DOCUMENT_TYPE_NODE) {
		return dukky_throw_dom_exception(ctx, "InvalidNodeTypeError", "a Range can't have its boundary there");
	}
	uint32_t length = length_of(node);
	duk_push_this(ctx);
	duk_dup(ctx, 0);
	duk_put_prop_string(ctx, -2, START_NODE);
	duk_push_uint(ctx, 0);
	duk_put_prop_string(ctx, -2, START_OFFSET);
	duk_dup(ctx, 0);
	duk_put_prop_string(ctx, -2, END_NODE);
	duk_push_uint(ctx, length);
	duk_put_prop_string(ctx, -2, END_OFFSET);
	return 0;
}

static duk_ret_t clone_range(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_idx_t self = duk_normalize_index(ctx, -1);
	duk_get_prop_string(ctx, self, START_NODE);
	push_range(ctx, -1);
	static const char *const names[] = { START_NODE, START_OFFSET, END_NODE, END_OFFSET };
	for (const char *name : names) {
		duk_get_prop_string(ctx, self, name);
		duk_put_prop_string(ctx, -2, name);
	}
	return 1;
}

static duk_ret_t detach(duk_context *ctx)
{
	return 0;
}

/* Calls visit(node, start, end) for each text node in the range, with the
 * part of its data in it (UTF-16 offsets) */
template <typename Visit>
static void for_each_text(const Bounds &bounds, Visit visit)
{
	if (compare(bounds.start, bounds.end) >= 0) {
		if (bounds.start.node == bounds.end.node && type_of(bounds.start.node) == DOM_TEXT_NODE &&
				bounds.start.offset == bounds.end.offset) {
			/* collapsed in a text: its point */
			visit(bounds.start.node, bounds.start.offset, bounds.end.offset);
		}
		return;
	}
	std::vector<Node> root_path = path_of(bounds.start.node);
	dom_node *root = root_path.front().get();
	/* the first node in the range */
	Node at;
	if (has_data(bounds.start.node)) {
		dom_node_ref(bounds.start.node);
		at = Node(bounds.start.node);
	} else {
		Node child = first_child_of(bounds.start.node);
		for (uint32_t i = 0; child && i < bounds.start.offset; i++) {
			child = next_sibling_of(child.get());
		}
		if (child) {
			at = std::move(child);
		} else {
			at = following(bounds.start.node, root, true);
		}
	}
	while (at) {
		Point point = { at.get(), 0 };
		if (at.get() != bounds.end.node && compare(point, bounds.end) >= 0) {
			break;
		}
		if (type_of(at.get()) == DOM_TEXT_NODE) {
			uint32_t start = at.get() == bounds.start.node ? bounds.start.offset : 0;
			uint32_t end = at.get() == bounds.end.node ? bounds.end.offset : length_of(at.get());
			visit(at.get(), start, end);
		}
		if (at.get() == bounds.end.node) {
			break;
		}
		at = following(at.get(), root, false);
	}
}

/* The page of the global object, laid out, or NULL */
static html_content *laid_out_page(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	window_private_t *window = static_cast<window_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	if (window == nullptr || window->htmlc == nullptr) {
		return nullptr;
	}
	html_content *page = window->htmlc;
	html_flush_rebox(page);
	return page->layout != nullptr && page->had_initial_layout ? page : nullptr;
}

/* A rect in viewport coordinates */
struct Rect {
	double x, y, width, height;
};

/* Whether the box, or one it is in, is position: fixed */
static bool is_fixed(struct box *box)
{
	for (; box != nullptr; box = box->parent) {
		if (box->style != nullptr && css_computed_position(box->style) == CSS_POSITION_FIXED) {
			return true;
		}
	}
	return false;
}

/* The text boxes of a text node: those whose qos_text_node is it, among
 * the boxes its parent element's box holds (an inline's: up to its end) */
static void text_boxes_of(dom_node *text, std::vector<struct box *> &boxes)
{
	Node parent = parent_of(text);
	if (!parent) {
		return;
	}
	struct box *parent_box = box_for_node(parent.get());
	if (parent_box == nullptr) {
		return;
	}
	if (parent_box->type == BOX_INLINE && parent_box->inline_end != nullptr) {
		for (struct box *b = parent_box->next; b != nullptr && b != parent_box->inline_end; b = b->next) {
			if (b->type == BOX_TEXT && b->qos_text_node == text) {
				boxes.push_back(b);
			}
		}
		return;
	}
	/* a block's: its descendants, depth first */
	std::vector<struct box *> pending;
	for (struct box *b = parent_box->children; b != nullptr; b = b->next) {
		pending.push_back(b);
	}
	size_t i = 0;
	while (i < pending.size()) {
		struct box *b = pending[i++];
		if (b->type == BOX_TEXT && b->qos_text_node == text) {
			boxes.push_back(b);
		}
		for (struct box *child = b->children; child != nullptr; child = child->next) {
			pending.push_back(child);
		}
	}
}

/* Whether a text box's whitespace was collapsed (box_construct_text) */
static bool is_collapsed(const struct box *box)
{
	uint8_t white_space = css_computed_white_space(box->style);
	return white_space == CSS_WHITE_SPACE_NORMAL || white_space == CSS_WHITE_SPACE_NOWRAP;
}

static bool is_space(char c)
{
	return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

/* A byte offset in the node's data as an offset in its rendered text (the
 * boxes' qos_text_start): whitespace runs collapsed to one space */
static size_t rendered_offset(const std::string &data, size_t offset, bool collapse)
{
	if (!collapse) {
		return offset;
	}
	size_t rendered = 0;
	size_t i = 0;
	while (i < offset) {
		if (is_space(data[i])) {
			rendered++;
			i++;
			while (i < offset && i < data.size() && is_space(data[i])) {
				i++;
			}
		} else {
			rendered++;
			i++;
		}
	}
	return rendered;
}

/* The width of a box's first bytes of text */
static int text_width(html_content *page, struct box *box, size_t bytes)
{
	if (bytes == 0) {
		return 0;
	}
	plot_font_style_t style;
	font_plot_style_from_css(&page->unit_len_ctx, box->style, &style);
	int width = 0;
	page->font_func->width(&style, box->text, bytes, &width);
	return width;
}

/* The rects of the range's text, in viewport coordinates */
static std::vector<Rect> rects_of(duk_context *ctx, const Bounds &bounds)
{
	std::vector<Rect> rects;
	html_content *page = laid_out_page(ctx);
	if (page == nullptr) {
		return rects;
	}
	int scroll_x = 0, scroll_y = 0;
	html_get_scroll(page, &scroll_x, &scroll_y);
	for_each_text(bounds, [&](dom_node *text, uint32_t start, uint32_t end) {
		std::vector<struct box *> boxes;
		text_boxes_of(text, boxes);
		if (boxes.empty()) {
			return;
		}
		std::string data = data_of(text);
		bool collapse = is_collapsed(boxes.front());
		size_t from = rendered_offset(data, utf8_offset(data, start), collapse);
		size_t to = rendered_offset(data, utf8_offset(data, end), collapse);
		for (struct box *box : boxes) {
			size_t box_from = box->qos_text_start;
			size_t box_to = box_from + box->length;
			size_t piece_from = from > box_from ? from : box_from;
			size_t piece_to = to < box_to ? to : box_to;
			if (piece_from > piece_to || (piece_from == piece_to && from != to)) {
				continue;
			}
			int x = 0, y = 0;
			box_coords(box, &x, &y);
			int left = text_width(page, box, piece_from - box_from);
			int right = piece_to == piece_from ? left : text_width(page, box, piece_to - box_from);
			bool is_viewport = is_fixed(box);
			Rect rect;
			rect.x = x + left - (is_viewport ? 0 : scroll_x);
			rect.y = y - (is_viewport ? 0 : scroll_y);
			rect.width = right - left;
			rect.height = box->height;
			rects.push_back(rect);
			if (from == to) {
				/* a collapsed range: one rect */
				break;
			}
		}
	});
	return rects;
}

/* Pushes new DOMRect(x, y, width, height) */
static void push_rect(duk_context *ctx, const Rect &rect)
{
	duk_get_global_string(ctx, "DOMRect");
	duk_push_number(ctx, rect.x);
	duk_push_number(ctx, rect.y);
	duk_push_number(ctx, rect.width);
	duk_push_number(ctx, rect.height);
	duk_new(ctx, 4);
}

static duk_ret_t get_client_rects(duk_context *ctx)
{
	std::vector<Rect> rects = rects_of(ctx, bounds_of_this(ctx));
	duk_push_array(ctx);
	duk_uarridx_t index = 0;
	for (const Rect &rect : rects) {
		push_rect(ctx, rect);
		duk_put_prop_index(ctx, -2, index++);
	}
	return 1;
}

static duk_ret_t get_bounding_client_rect(duk_context *ctx)
{
	std::vector<Rect> rects = rects_of(ctx, bounds_of_this(ctx));
	Rect bounding = { 0, 0, 0, 0 };
	bool is_first = true;
	for (const Rect &rect : rects) {
		if (is_first) {
			bounding = rect;
			is_first = false;
			continue;
		}
		double x1 = bounding.x + bounding.width > rect.x + rect.width ? bounding.x + bounding.width
			: rect.x + rect.width;
		double y1 = bounding.y + bounding.height > rect.y + rect.height ? bounding.y + bounding.height
			: rect.y + rect.height;
		bounding.x = bounding.x < rect.x ? bounding.x : rect.x;
		bounding.y = bounding.y < rect.y ? bounding.y : rect.y;
		bounding.width = x1 - bounding.x;
		bounding.height = y1 - bounding.y;
	}
	push_rect(ctx, bounding);
	return 1;
}

/* The text in the range (DOM, "stringifier") */
static duk_ret_t to_string(duk_context *ctx)
{
	Bounds bounds = bounds_of_this(ctx);
	std::string text;
	for_each_text(bounds, [&](dom_node *node, uint32_t start, uint32_t end) {
		std::string data = data_of(node);
		size_t from = utf8_offset(data, start);
		size_t to = utf8_offset(data, end);
		if (to > from) {
			text.append(data, from, to - from);
		}
	});
	duk_push_lstring(ctx, text.data(), text.size());
	return 1;
}

}

/* document.createRange() (this: the document) */
duk_ret_t dukky_range_create(duk_context *ctx)
{
	duk_push_this(ctx);
	range::push_range(ctx, -1);
	return 1;
}

void dukky_range_install(duk_context *ctx)
{
	duk_push_c_function(ctx, range::range_construct, 0);
	duk_push_object(ctx);
	static const struct {
		const char *name;
		duk_c_function getter;
	} attributes[] = {
		{"startContainer", range::start_container},
		{"startOffset", range::start_offset},
		{"endContainer", range::end_container},
		{"endOffset", range::end_offset},
		{"collapsed", range::collapsed},
		{"commonAncestorContainer", range::common_ancestor_container},
	};
	for (const auto &attribute : attributes) {
		duk_push_string(ctx, attribute.name);
		duk_push_c_function(ctx, attribute.getter, 0);
		duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE |
			DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	}
	static const struct {
		const char *name;
		duk_c_function method;
		duk_idx_t arguments;
	} methods[] = {
		{"setStart", range::set_start, 2},
		{"setEnd", range::set_end, 2},
		{"setStartBefore", range::set_start_before, 1},
		{"setStartAfter", range::set_start_after, 1},
		{"setEndBefore", range::set_end_before, 1},
		{"setEndAfter", range::set_end_after, 1},
		{"collapse", range::collapse, 1},
		{"selectNode", range::select_node, 1},
		{"selectNodeContents", range::select_node_contents, 1},
		{"cloneRange", range::clone_range, 0},
		{"detach", range::detach, 0},
		{"getClientRects", range::get_client_rects, 0},
		{"getBoundingClientRect", range::get_bounding_client_rect, 0},
		{"toString", range::to_string, 0},
	};
	for (const auto &method : methods) {
		duk_push_c_function(ctx, method.method, method.arguments);
		duk_put_prop_string(ctx, -2, method.name);
	}
	static const struct {
		const char *name;
		unsigned int value;
	} constants[] = {
		{"START_TO_START", 0}, {"START_TO_END", 1}, {"END_TO_END", 2}, {"END_TO_START", 3},
	};
	for (const auto &constant : constants) {
		duk_push_uint(ctx, constant.value);
		duk_put_prop_string(ctx, -2, constant.name);
		duk_push_uint(ctx, constant.value);
		duk_put_prop_string(ctx, -3, constant.name);
	}
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, RANGE_PROTOTYPE);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "Range");
}
