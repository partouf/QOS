/* NetSurf on QOS: window.getComputedStyle (CSSOM): a read-only, live
 * CSSStyleDeclaration over an element's computed style. Each value is
 * worked out when it is read (a Proxy's get trap): for an element that is
 * laid out, sizes, margins, paddings and border widths are the used values
 * of its box (as browsers give them); otherwise the computed values
 * (box_computed_style: its box's style, or selected when it has none). A
 * rebuild of the box tree that is pending (the DOM changed) is done first.
 * A disconnected element and a pseudo-element (not supported yet) get the
 * empty declaration CSSOM gives then. Installed by dukky_globals.cpp.
 * Copied to content/handlers/javascript/duktape by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <climits>
#include <initializer_list>
#include <utility>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "css/utils.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/private.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

/* On a declaration's target: its element (a reference held), or none */
#define ELEMENT_MAGIC MAGIC(COMPUTED_STYLE_ELEMENT)
/* On the global object: the Proxy's traps */
#define HANDLER_MAGIC MAGIC(COMPUTED_STYLE_HANDLER)
/* On the traps: Reflect */
#define REFLECT_MAGIC MAGIC(COMPUTED_STYLE_REFLECT)

namespace computed_style {

/* layout's AUTO (html/layout_internal.h): a used length layout left open */
constexpr int AUTO = INT_MIN;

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

/* What a value is worked out from */
struct Element {
	html_content *page;
	dom_node *node;
	const css_computed_style *style;
	struct box *box;	/* its box, when it is laid out, else NULL */
};

/* -- Values --------------------------------------------------------------- */

/* A number as CSS writes it: up to 3 decimals, no trailing zeros */
static void add_number(Text &out, double value)
{
	char text[48];
	snprintf(text, sizeof(text), "%.3f", value);
	char *end = text + strlen(text);
	while (end > text && end[-1] == '0') {
		*--end = '\0';
	}
	if (end > text && end[-1] == '.') {
		*--end = '\0';
	}
	if (strcmp(text, "-0") == 0) {
		strcpy(text, "0");
	}
	out.add(text);
}

static void add_px(Text &out, double value)
{
	add_number(out, value);
	out.add("px");
}

/* A length of the style: px, or a percentage as it is */
static void add_length(Text &out, const Element &e, css_fixed length, css_unit unit)
{
	if (unit == CSS_UNIT_PCT) {
		add_number(out, FIXTOFLT(length));
		out.add("%");
		return;
	}
	add_px(out, FIXTOFLT(css_unit_len2device_px(e.style, &e.page->unit_len_ctx, length, unit)));
}

static void add_color(Text &out, css_color color)
{
	char text[64];
	unsigned alpha = (color >> 24) & 0xff;
	if (alpha == 0xff) {
		snprintf(text, sizeof(text), "rgb(%u, %u, %u)", (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff);
		out.add(text);
		return;
	}
	snprintf(text, sizeof(text), "rgba(%u, %u, %u, ", (color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff);
	out.add(text);
	add_number(out, alpha / 255.0);
	out.add(")");
}

/* The name of a keyword value: names[value - 1] (0 is inherit, which a
 * computed style doesn't have) */
static void add_keyword(Text &out, uint8_t value, std::initializer_list<const char *> names)
{
	if (value >= 1 && value <= names.size()) {
		out.add(names.begin()[value - 1]);
	}
}

static css_color current_color(const Element &e)
{
	css_color color = 0;
	css_computed_color(e.style, &color);
	return color;
}

/* Laid out as a box of its own (an inline's sizes are its computed ones) */
static bool has_used_box(const Element &e)
{
	return e.box != nullptr && (e.box->type != BOX_INLINE || e.box->object != nullptr ||
		(e.box->flags & IS_REPLACED));
}

/* A used length of the box (an int of layout), or the computed one */
using LengthGetter = uint8_t (*)(const css_computed_style *, css_fixed *, css_unit *);
static void add_used_or_computed(Text &out, const Element &e, int used, LengthGetter getter, uint8_t set,
	const char *otherwise)
{
	if (has_used_box(e) && used != AUTO) {
		add_px(out, used);
		return;
	}
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	if (getter(e.style, &length, &unit) == set) {
		add_length(out, e, length, unit);
	} else {
		out.add(otherwise);
	}
}

static bool is_border_box(const Element &e)
{
	return css_computed_box_sizing(e.style) == CSS_BOX_SIZING_BORDER_BOX;
}

static void add_size(Text &out, const Element &e, bool width)
{
	if (has_used_box(e)) {
		struct box *b = e.box;
		int size = width ? b->width : b->height;
		if (is_border_box(e)) {
			size += width ? b->padding[LEFT] + b->padding[RIGHT] + b->border[LEFT].width + b->border[RIGHT].width
				      : b->padding[TOP] + b->padding[BOTTOM] + b->border[TOP].width +
						b->border[BOTTOM].width;
		}
		add_px(out, size);
		return;
	}
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = width ? css_computed_width(e.style, &length, &unit) : css_computed_height(e.style, &length, &unit);
	if (type == CSS_WIDTH_SET) {
		add_length(out, e, length, unit);
	} else {
		out.add("auto");
	}
}

using StyleGetter = uint8_t (*)(const css_computed_style *);
using ColorGetter = uint8_t (*)(const css_computed_style *, css_color *);

static void add_border_width(Text &out, const Element &e, int side, StyleGetter style_of, LengthGetter width_of)
{
	uint8_t style = style_of(e.style);
	if (style == CSS_BORDER_STYLE_NONE || style == CSS_BORDER_STYLE_HIDDEN) {
		out.add("0px");
		return;
	}
	if (has_used_box(e)) {
		add_px(out, e.box->border[side].width);
		return;
	}
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	switch (width_of(e.style, &length, &unit)) {
	case CSS_BORDER_WIDTH_THIN:
		out.add("1px");
		break;
	case CSS_BORDER_WIDTH_THICK:
		out.add("5px");
		break;
	case CSS_BORDER_WIDTH_WIDTH:
		add_length(out, e, length, unit);
		break;
	default:
		out.add("3px");
		break;
	}
}

static void add_border_style(Text &out, uint8_t style)
{
	add_keyword(out, style,
		{"none", "hidden", "dotted", "dashed", "solid", "double", "groove", "ridge", "inset", "outset"});
}

static void add_border_color(Text &out, const Element &e, ColorGetter color_of)
{
	css_color color = 0;
	if (color_of(e.style, &color) == CSS_BORDER_COLOR_CURRENT_COLOR) {
		color = current_color(e);
	}
	add_color(out, color);
}

static void add_overflow(Text &out, uint8_t overflow)
{
	add_keyword(out, overflow, {"visible", "hidden", "scroll", "auto"});
}

static void add_font_size(Text &out, const Element &e)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	css_computed_font_size(e.style, &length, &unit);
	add_length(out, e, length, unit);
}

static double font_size_px(const Element &e)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	css_computed_font_size(e.style, &length, &unit);
	return FIXTOFLT(css_unit_len2device_px(e.style, &e.page->unit_len_ctx, length, unit));
}

static void add_font_family(Text &out, const Element &e)
{
	lwc_string **names = nullptr;
	uint8_t generic = css_computed_font_family(e.style, &names);
	bool first = true;
	for (lwc_string **name = names; name != nullptr && *name != nullptr; name++) {
		const char *text = lwc_string_data(*name);
		size_t length = lwc_string_length(*name);
		bool quote = memchr(text, ' ', length) != nullptr;
		out.add(first ? "" : ", ");
		out.add(quote ? "\"" : "");
		out.add(text, length);
		out.add(quote ? "\"" : "");
		first = false;
	}
	static const char *const generics[] = {nullptr, "serif", "sans-serif", "cursive", "fantasy", "monospace"};
	if (generic >= 1 && generic <= 5) {
		out.add(first ? "" : ", ");
		out.add(generics[generic]);
	}
}

static void add_font_weight(Text &out, uint8_t weight)
{
	static const char *const weights[] = {"400", "400", "700", "700", "400", "100", "200", "300",
		"400", "500", "600", "700", "800", "900"};
	if (weight < sizeof(weights) / sizeof(weights[0])) {
		out.add(weights[weight]);
	}
}

static void add_line_height(Text &out, const Element &e)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	switch (css_computed_line_height(e.style, &length, &unit)) {
	case CSS_LINE_HEIGHT_NUMBER:
		add_px(out, FIXTOFLT(length) * font_size_px(e));
		break;
	case CSS_LINE_HEIGHT_DIMENSION:
		if (unit == CSS_UNIT_PCT) {
			add_px(out, FIXTOFLT(length) / 100.0 * font_size_px(e));
		} else {
			add_length(out, e, length, unit);
		}
		break;
	default:
		out.add("normal");
		break;
	}
}

static void add_text_decoration_line(Text &out, uint8_t decoration)
{
	if (decoration == CSS_TEXT_DECORATION_NONE || (decoration & 0xf) == 0) {
		out.add("none");
		return;
	}
	bool first = true;
	for (auto [bit, name] : {std::pair{CSS_TEXT_DECORATION_UNDERLINE, "underline"},
			std::pair{CSS_TEXT_DECORATION_OVERLINE, "overline"},
			std::pair{CSS_TEXT_DECORATION_LINE_THROUGH, "line-through"},
			std::pair{CSS_TEXT_DECORATION_BLINK, "blink"}}) {
		if (decoration & bit) {
			out.add(first ? "" : " ");
			out.add(name);
			first = false;
		}
	}
}

static void add_offset(Text &out, const Element &e, LengthGetter offset_of)
{
	css_fixed length = 0;
	css_unit unit = CSS_UNIT_PX;
	if (offset_of(e.style, &length, &unit) == CSS_TOP_SET) {
		add_length(out, e, length, unit);
	} else {
		out.add("auto");
	}
}

/* -- The properties --------------------------------------------------------- */

using Serializer = void (*)(Text &, const Element &);

struct Property {
	const char *name;
	Serializer serialize;
};

#define KEYWORD(getter, ...) [](Text &out, const Element &e) { add_keyword(out, getter(e.style), {__VA_ARGS__}); }

/* In alphabetical order (item() and length follow it) */
static const Property properties[] = {
	{"align-content", KEYWORD(css_computed_align_content, "stretch", "flex-start", "flex-end", "center",
		"space-between", "space-around", "space-evenly")},
	{"align-items", KEYWORD(css_computed_align_items, "stretch", "flex-start", "flex-end", "center",
		"baseline")},
	{"align-self", KEYWORD(css_computed_align_self, "stretch", "flex-start", "flex-end", "center", "baseline",
		"auto")},
	{"background-attachment", KEYWORD(css_computed_background_attachment, "fixed", "scroll")},
	{"background-color", [](Text &out, const Element &e) {
		css_color color = 0;
		if (css_computed_background_color(e.style, &color) == CSS_BACKGROUND_COLOR_CURRENT_COLOR) {
			color = current_color(e);
		}
		add_color(out, color);
	}},
	{"background-image", [](Text &out, const Element &e) {
		lwc_string *url = nullptr;
		if (css_computed_background_image(e.style, &url) == CSS_BACKGROUND_IMAGE_IMAGE && url != nullptr) {
			out.add("url(\"");
			out.add(lwc_string_data(url), lwc_string_length(url));
			out.add("\")");
		} else {
			out.add("none");
		}
	}},
	{"background-repeat", KEYWORD(css_computed_background_repeat, "repeat-x", "repeat-y", "repeat",
		"no-repeat")},
	{"border-bottom-color", [](Text &out, const Element &e) {
		add_border_color(out, e, css_computed_border_bottom_color);
	}},
	{"border-bottom-style", [](Text &out, const Element &e) {
		add_border_style(out, css_computed_border_bottom_style(e.style));
	}},
	{"border-bottom-width", [](Text &out, const Element &e) {
		add_border_width(out, e, BOTTOM, css_computed_border_bottom_style, css_computed_border_bottom_width);
	}},
	{"border-collapse", KEYWORD(css_computed_border_collapse, "separate", "collapse")},
	{"border-left-color", [](Text &out, const Element &e) {
		add_border_color(out, e, css_computed_border_left_color);
	}},
	{"border-left-style", [](Text &out, const Element &e) {
		add_border_style(out, css_computed_border_left_style(e.style));
	}},
	{"border-left-width", [](Text &out, const Element &e) {
		add_border_width(out, e, LEFT, css_computed_border_left_style, css_computed_border_left_width);
	}},
	{"border-right-color", [](Text &out, const Element &e) {
		add_border_color(out, e, css_computed_border_right_color);
	}},
	{"border-right-style", [](Text &out, const Element &e) {
		add_border_style(out, css_computed_border_right_style(e.style));
	}},
	{"border-right-width", [](Text &out, const Element &e) {
		add_border_width(out, e, RIGHT, css_computed_border_right_style, css_computed_border_right_width);
	}},
	{"border-top-color", [](Text &out, const Element &e) {
		add_border_color(out, e, css_computed_border_top_color);
	}},
	{"border-top-style", [](Text &out, const Element &e) {
		add_border_style(out, css_computed_border_top_style(e.style));
	}},
	{"border-top-width", [](Text &out, const Element &e) {
		add_border_width(out, e, TOP, css_computed_border_top_style, css_computed_border_top_width);
	}},
	{"bottom", [](Text &out, const Element &e) { add_offset(out, e, css_computed_bottom); }},
	{"box-sizing", KEYWORD(css_computed_box_sizing, "content-box", "border-box")},
	{"clear", KEYWORD(css_computed_clear, "none", "left", "right", "both")},
	{"color", [](Text &out, const Element &e) { add_color(out, current_color(e)); }},
	{"direction", KEYWORD(css_computed_direction, "ltr", "rtl")},
	{"display", [](Text &out, const Element &e) {
		dom_node *parent = nullptr;
		bool is_root = dom_node_get_parent_node(e.node, &parent) == DOM_NO_ERR && parent != nullptr &&
			[&] {
				dom_node_type type = DOM_ELEMENT_NODE;
				dom_node_get_node_type(parent, &type);
				return type == DOM_DOCUMENT_NODE;
			}();
		if (parent != nullptr) {
			dom_node_unref(parent);
		}
		add_keyword(out, ns_computed_display(e.style, is_root),
			{"inline", "block", "list-item", "run-in", "inline-block", "table", "inline-table",
				"table-row-group", "table-header-group", "table-footer-group", "table-row",
				"table-column-group", "table-column", "table-cell", "table-caption", "none", "flex",
				"inline-flex", "grid", "inline-grid"});
	}},
	{"flex-basis", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		switch (css_computed_flex_basis(e.style, &length, &unit)) {
		case CSS_FLEX_BASIS_SET:
			add_length(out, e, length, unit);
			break;
		case CSS_FLEX_BASIS_CONTENT:
			out.add("content");
			break;
		default:
			out.add("auto");
			break;
		}
	}},
	{"flex-direction", KEYWORD(css_computed_flex_direction, "row", "row-reverse", "column", "column-reverse")},
	{"flex-grow", [](Text &out, const Element &e) {
		css_fixed number = 0;
		css_computed_flex_grow(e.style, &number);
		add_number(out, FIXTOFLT(number));
	}},
	{"flex-shrink", [](Text &out, const Element &e) {
		css_fixed number = 0;
		css_computed_flex_shrink(e.style, &number);
		add_number(out, FIXTOFLT(number));
	}},
	{"flex-wrap", KEYWORD(css_computed_flex_wrap, "nowrap", "wrap", "wrap-reverse")},
	{"float", KEYWORD(css_computed_float, "left", "right", "none")},
	{"font-family", add_font_family},
	{"font-size", add_font_size},
	{"font-style", KEYWORD(css_computed_font_style, "normal", "italic", "oblique")},
	{"font-variant", KEYWORD(css_computed_font_variant, "normal", "small-caps")},
	{"font-weight", [](Text &out, const Element &e) { add_font_weight(out, css_computed_font_weight(e.style)); }},
	{"height", [](Text &out, const Element &e) { add_size(out, e, false); }},
	{"justify-content", KEYWORD(css_computed_justify_content, "flex-start", "flex-end", "center",
		"space-between", "space-around", "space-evenly")},
	{"left", [](Text &out, const Element &e) { add_offset(out, e, css_computed_left); }},
	{"line-height", add_line_height},
	{"margin-bottom", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->margin[BOTTOM] : AUTO, css_computed_margin_bottom,
			CSS_MARGIN_SET, "auto");
	}},
	{"margin-left", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->margin[LEFT] : AUTO, css_computed_margin_left,
			CSS_MARGIN_SET, "auto");
	}},
	{"margin-right", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->margin[RIGHT] : AUTO, css_computed_margin_right,
			CSS_MARGIN_SET, "auto");
	}},
	{"margin-top", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->margin[TOP] : AUTO, css_computed_margin_top,
			CSS_MARGIN_SET, "auto");
	}},
	{"max-height", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		if (css_computed_max_height(e.style, &length, &unit) == CSS_MAX_HEIGHT_SET) {
			add_length(out, e, length, unit);
		} else {
			out.add("none");
		}
	}},
	{"max-width", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		if (css_computed_max_width(e.style, &length, &unit) == CSS_MAX_WIDTH_SET) {
			add_length(out, e, length, unit);
		} else {
			out.add("none");
		}
	}},
	{"min-height", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		if (css_computed_min_height(e.style, &length, &unit) == CSS_MIN_HEIGHT_SET) {
			add_length(out, e, length, unit);
		} else {
			out.add("auto");
		}
	}},
	{"min-width", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		if (css_computed_min_width(e.style, &length, &unit) == CSS_MIN_WIDTH_SET) {
			add_length(out, e, length, unit);
		} else {
			out.add("auto");
		}
	}},
	{"opacity", [](Text &out, const Element &e) {
		css_fixed opacity = 0;
		css_computed_opacity(e.style, &opacity);
		add_number(out, FIXTOFLT(opacity));
	}},
	{"order", [](Text &out, const Element &e) {
		int32_t order = 0;
		css_computed_order(e.style, &order);
		add_number(out, order);
	}},
	{"overflow", [](Text &out, const Element &e) {
		uint8_t x = css_computed_overflow_x(e.style);
		uint8_t y = css_computed_overflow_y(e.style);
		add_overflow(out, x);
		if (y != x) {
			out.add(" ");
			add_overflow(out, y);
		}
	}},
	{"overflow-x", [](Text &out, const Element &e) { add_overflow(out, css_computed_overflow_x(e.style)); }},
	{"overflow-y", [](Text &out, const Element &e) { add_overflow(out, css_computed_overflow_y(e.style)); }},
	{"padding-bottom", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->padding[BOTTOM] : AUTO, css_computed_padding_bottom,
			CSS_PADDING_SET, "0px");
	}},
	{"padding-left", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->padding[LEFT] : AUTO, css_computed_padding_left,
			CSS_PADDING_SET, "0px");
	}},
	{"padding-right", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->padding[RIGHT] : AUTO, css_computed_padding_right,
			CSS_PADDING_SET, "0px");
	}},
	{"padding-top", [](Text &out, const Element &e) {
		add_used_or_computed(out, e, e.box ? e.box->padding[TOP] : AUTO, css_computed_padding_top,
			CSS_PADDING_SET, "0px");
	}},
	{"position", KEYWORD(css_computed_position, "static", "relative", "absolute", "fixed", "sticky")},
	{"right", [](Text &out, const Element &e) { add_offset(out, e, css_computed_right); }},
	{"table-layout", KEYWORD(css_computed_table_layout, "auto", "fixed")},
	{"text-align", KEYWORD(css_computed_text_align, "start", "left", "right", "center", "justify", "start",
		"-webkit-left", "-webkit-center", "-webkit-right")},
	{"text-decoration-line", [](Text &out, const Element &e) {
		add_text_decoration_line(out, css_computed_text_decoration(e.style));
	}},
	{"text-transform", KEYWORD(css_computed_text_transform, "capitalize", "uppercase", "lowercase", "none")},
	{"top", [](Text &out, const Element &e) { add_offset(out, e, css_computed_top); }},
	{"vertical-align", [](Text &out, const Element &e) {
		css_fixed length = 0;
		css_unit unit = CSS_UNIT_PX;
		uint8_t align = css_computed_vertical_align(e.style, &length, &unit);
		if (align == CSS_VERTICAL_ALIGN_SET) {
			add_length(out, e, length, unit);
		} else {
			add_keyword(out, align, {"baseline", "sub", "super", "top", "text-top", "middle", "bottom",
				"text-bottom"});
		}
	}},
	{"visibility", KEYWORD(css_computed_visibility, "visible", "hidden", "collapse")},
	{"white-space", KEYWORD(css_computed_white_space, "normal", "pre", "nowrap", "pre-wrap", "pre-line")},
	{"width", [](Text &out, const Element &e) { add_size(out, e, true); }},
	{"z-index", [](Text &out, const Element &e) {
		int32_t z_index = 0;
		if (css_computed_z_index(e.style, &z_index) == CSS_Z_INDEX_SET) {
			add_number(out, FIXTOINT(z_index)); /* (libcss keeps it fixed point) */
		} else {
			out.add("auto");
		}
	}},
};

constexpr size_t PROPERTY_COUNT = sizeof(properties) / sizeof(properties[0]);

/* The property named name (dashed, lower case), or NULL */
static const Property *property_named(const char *name, size_t length)
{
	for (const auto &property : properties) {
		if (strlen(property.name) == length && memcmp(property.name, name, length) == 0) {
			return &property;
		}
	}
	return nullptr;
}

/* The property of a key: its dashed name (font-size), its IDL attribute
 * (fontSize, cssFloat), or NULL */
static const Property *property_of_key(const char *key, size_t length)
{
	if (length == 8 && memcmp(key, "cssFloat", 8) == 0) {
		return property_named("float", 5);
	}
	char dashed[64];
	size_t at = 0;
	for (size_t i = 0; i < length; i++) {
		char c = key[i];
		if (at + 2 >= sizeof(dashed)) {
			return nullptr;
		}
		if (c >= 'A' && c <= 'Z') {
			dashed[at++] = '-';
			dashed[at++] = static_cast<char>(c - 'A' + 'a');
		} else {
			dashed[at++] = c;
		}
	}
	return property_named(dashed, at);
}

/* -- The declaration -------------------------------------------------------- */

/* The page of the global object, or NULL */
static html_content *page_of(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto window = static_cast<window_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	return window != nullptr ? window->htmlc : nullptr;
}

/* The element of the declaration's target at idx, or NULL */
static dom_node *element_of(duk_context *ctx, duk_idx_t idx)
{
	duk_get_prop_string(ctx, idx, ELEMENT_MAGIC);
	auto element = static_cast<dom_node *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return element;
}

/* The value of a property of the element, into out ("" when there's no
 * style yet) */
static void serialize(Text &out, duk_context *ctx, dom_node *node, const Property &property)
{
	html_content *page = page_of(ctx);
	if (page == nullptr || node == nullptr) {
		return;
	}
	/* what the DOM says now; lengths at the viewport's size now (scripts
	 * may run before the page is laid out) */
	html_flush_rebox(page);
	html_get_dimensions(page);
	css_select_results *owned = nullptr;
	const css_computed_style *style = box_computed_style(page, node, &owned);
	if (style != nullptr) {
		Element e{page, node, style, box_for_node(node)};
		/* the box's sizes once the page was laid out */
		if (e.box != nullptr && (e.box->style != style || !page->had_initial_layout)) {
			e.box = nullptr;
		}
		property.serialize(out, e);
	}
	if (owned != nullptr) {
		css_select_results_destroy(owned);
	}
}

/* Pushes the value of a property of the declaration at target_idx */
static void push_value(duk_context *ctx, duk_idx_t target_idx, const Property &property)
{
	Text value;
	serialize(value, ctx, element_of(ctx, target_idx), property);
	if (value.has_failed) {
		value.release();
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	duk_push_lstring(ctx, value.data != nullptr ? value.data : "", value.length);
	value.release();
}

/* getPropertyValue(property) */
static duk_ret_t get_property_value(duk_context *ctx)
{
	duk_size_t length = 0;
	const char *name = duk_to_lstring(ctx, 0, &length);
	char lower[64];
	if (length >= sizeof(lower)) {
		duk_push_string(ctx, "");
		return 1;
	}
	for (size_t i = 0; i < length; i++) {
		lower[i] = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] - 'A' + 'a') : name[i];
	}
	const Property *property = property_named(lower, length);
	duk_push_this(ctx);
	if (property == nullptr || element_of(ctx, -1) == nullptr) {
		duk_push_string(ctx, "");
		return 1;
	}
	push_value(ctx, -1, *property);
	return 1;
}

/* item(index): the name of the index-th property, "" past the end */
static duk_ret_t item(duk_context *ctx)
{
	duk_uint_t index = duk_to_uint32(ctx, 0);
	duk_push_this(ctx);
	if (element_of(ctx, -1) == nullptr || index >= PROPERTY_COUNT) {
		duk_push_string(ctx, "");
	} else {
		duk_push_string(ctx, properties[index].name);
	}
	return 1;
}

static duk_ret_t get_length(duk_context *ctx)
{
	duk_push_this(ctx);
	duk_push_uint(ctx, element_of(ctx, -1) != nullptr ? PROPERTY_COUNT : 0);
	return 1;
}

static duk_ret_t empty_string(duk_context *ctx)
{
	duk_push_string(ctx, "");
	return 1;
}

static duk_ret_t push_null(duk_context *ctx)
{
	duk_push_null(ctx);
	return 1;
}

/* setProperty, removeProperty, cssText's setter: a computed style is read
 * only */
static duk_ret_t read_only(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_ERROR, "NoModificationAllowedError: a computed style is read-only");
}

/* The finalizer of a target: the element's reference goes */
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

/* Reflect.method(arguments 0..count-1) */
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

/* The property a key at idx names (an attribute of every declaration: "" when it has no element) */
static const Property *key_property(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_string(ctx, idx)) {
		return nullptr;
	}
	duk_size_t length = 0;
	const char *key = duk_get_lstring(ctx, idx, &length);
	return property_of_key(key, length);
}

static duk_ret_t trap_get(duk_context *ctx)
{
	const Property *property = key_property(ctx, 1);
	if (property == nullptr) {
		return forward(ctx, "get", 3);
	}
	push_value(ctx, 0, *property);
	return 1;
}

static duk_ret_t trap_has(duk_context *ctx)
{
	if (key_property(ctx, 1) != nullptr) {
		duk_push_boolean(ctx, true);
		return 1;
	}
	return forward(ctx, "has", 2);
}

/* The traps, made once per global object */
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
	duk_push_c_function(ctx, trap_has, 2);
	duk_put_prop_string(ctx, -2, "has");
	duk_get_global_string(ctx, "Reflect");
	duk_put_prop_string(ctx, -2, REFLECT_MAGIC);
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, HANDLER_MAGIC);
	duk_remove(ctx, -2);
}

/* Whether the node is in its document */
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

/* window.getComputedStyle(elt, pseudoElt) */
static duk_ret_t get_computed_style(duk_context *ctx)
{
	duk_idx_t count = duk_get_top(ctx);
	duk_get_global_string(ctx, "Element");
	if (count < 1 || !duk_is_object(ctx, 0) || !duk_instanceof(ctx, 0, -1)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR,
			"getComputedStyle: parameter 1 is not of type 'Element'");
	}
	duk_pop(ctx);
	duk_get_prop_string(ctx, 0, PRIVATE_MAGIC);
	auto priv = static_cast<node_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	dom_node *element = priv != nullptr ? priv->node : nullptr;

	/* a pseudo-element (not supported yet), a disconnected element: the
	 * empty declaration */
	if (count >= 2 && !duk_is_null(ctx, 1) && !duk_is_undefined(ctx, 1)) {
		duk_size_t length = 0;
		duk_to_lstring(ctx, 1, &length);
		if (length != 0) {
			element = nullptr;
		}
	}
	if (element != nullptr && !is_connected(element)) {
		element = nullptr;
	}

	/* the target: a CSSStyleDeclaration with its members */
	if (dukky_create_object(ctx, PROTO_NAME(CSSSTYLEDECLARATION), 0) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "the declaration couldn't be made");
	}
	duk_push_pointer(ctx, element != nullptr ? dom_node_ref(element) : nullptr);
	duk_put_prop_string(ctx, -2, ELEMENT_MAGIC);
	duk_push_c_function(ctx, finalize, 1);
	duk_set_finalizer(ctx, -2);
	static const struct {
		const char *name;
		duk_c_function function;
		duk_idx_t count;
	} methods[] = {
		{"getPropertyValue", get_property_value, 1},
		{"getPropertyPriority", empty_string, 1},
		{"item", item, 1},
		{"setProperty", read_only, DUK_VARARGS},
		{"removeProperty", read_only, 1},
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
		{"length", get_length, nullptr},
		{"cssText", empty_string, read_only},
		{"parentRule", push_null, nullptr},
	};
	for (const auto &attribute : attributes) {
		duk_push_string(ctx, attribute.name);
		duk_push_c_function(ctx, attribute.getter, 0);
		duk_uint_t flags = DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE;
		if (attribute.setter != nullptr) {
			duk_push_c_function(ctx, attribute.setter, 1);
			flags |= DUK_DEFPROP_HAVE_SETTER;
		}
		duk_def_prop(ctx, -2 - (attribute.setter != nullptr ? 2 : 1), flags);
	}
	push_handler(ctx);
	duk_push_proxy(ctx, 0);
	return 1;
}

}

void dukky_computed_style_install(duk_context *ctx)
{
	duk_push_c_function(ctx, computed_style::get_computed_style, DUK_VARARGS);
	duk_put_global_string(ctx, "getComputedStyle");
}
