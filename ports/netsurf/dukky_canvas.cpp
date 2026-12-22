/* NetSurf on QOS: the canvas's 2D drawing (HTML, "CanvasRenderingContext2D")
 * with PlutoVG: the state (save, restore; the styles, globalAlpha,
 * globalCompositeOperation, the line's settings and dashes, font,
 * textAlign, textBaseline) and transforms, paths (moveTo to roundRect,
 * fill, stroke, clip), the rectangles (clearRect, fillRect, strokeRect),
 * colours (CSS's forms), linear and radial gradients, text (fillText,
 * strokeText, measureText: the frontend's font files of the generic
 * families, desktop/font_files.h) and drawImage (of a canvas or a loaded
 * img). NetSurf's own context keeps the canvas's pixels in a bitmap (RGBA,
 * alpha not premultiplied) and copies ImageData in and out; the drawing is
 * done on a PlutoVG surface (ARGB, premultiplied) and copied into the
 * bitmap after (a scheduled flush, and before the bitmap is read: getImageData,
 * putImageData, drawImage of this canvas). A path's points are transformed
 * when added (the spec's). Not here: patterns, Path2D, shadows, filters,
 * isPointInPath/isPointInStroke, getTransform, the blend modes
 * (multiply, ...: assigning one is ignored), web fonts in fillText.
 * Copied to content/handlers/javascript/duktape by hand. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <plutovg/plutovg.h>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "utils/corestrings.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "netsurf/mouse.h"
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"
#include "desktop/font_files.h"
#include "desktop/scrollbar.h"
#include "content/content.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/private.h"
#include "css/hints.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

/* On a context: its fill and stroke styles (a string or a gradient) and
 * the stack of them saved */
#define FILL_STYLE MAGIC(CANVAS_FILL_STYLE)
#define STROKE_STYLE MAGIC(CANVAS_STROKE_STYLE)
#define STYLE_STACK MAGIC(CANVAS_STYLE_STACK)
/* On a CanvasGradient: "linear" or "radial", its numbers, its stops
 * ([offset, r, g, b, a] in the order added) */
#define GRADIENT_KIND MAGIC(CANVAS_GRADIENT_KIND)
#define GRADIENT_POINTS MAGIC(CANVAS_GRADIENT_POINTS)
#define GRADIENT_STOPS MAGIC(CANVAS_GRADIENT_STOPS)
/* The CanvasGradient prototype, kept by the global object */
#define GRADIENT_PROTOTYPE MAGIC(CANVAS_GRADIENT_PROTOTYPE)

struct qos_canvas;

namespace canvas {

struct Color {
	float r, g, b, a;
};

/* The drawing state (the styles' values live on the JS object) */
struct State {
	plutovg_matrix_t matrix;
	Color fill_color;
	Color stroke_color;
	bool is_fill_gradient;
	bool is_stroke_gradient;
	float alpha;
	plutovg_operator_t op;
	std::string op_name;
	float line_width;
	plutovg_line_cap_t line_cap;
	plutovg_line_join_t line_join;
	float miter_limit;
	std::vector<float> dashes;
	float dash_offset;
	std::string font;
	enum font_files_family family;
	bool is_bold;
	bool is_italic;
	float font_size;
	std::string text_align;
	std::string text_baseline;
};

static State initial_state()
{
	State state;
	plutovg_matrix_init_identity(&state.matrix);
	state.fill_color = Color{0, 0, 0, 1};
	state.stroke_color = Color{0, 0, 0, 1};
	state.is_fill_gradient = false;
	state.is_stroke_gradient = false;
	state.alpha = 1;
	state.op = PLUTOVG_OPERATOR_SRC_OVER;
	state.op_name = "source-over";
	state.line_width = 1;
	state.line_cap = PLUTOVG_LINE_CAP_BUTT;
	state.line_join = PLUTOVG_LINE_JOIN_MITER;
	state.miter_limit = 10;
	state.dash_offset = 0;
	state.font = "10px sans-serif";
	state.family = FONT_FILES_SANS_SERIF;
	state.is_bold = false;
	state.is_italic = false;
	state.font_size = 10;
	state.text_align = "start";
	state.text_baseline = "alphabetic";
	return state;
}

}

/* A context's drawing: its surface and canvas (PlutoVG), its path (in the
 * surface's coordinates), the states */
struct qos_canvas {
	canvas_rendering_context2d_private_t *priv;
	struct bitmap *bitmap;		/* the bitmap the surface is for */
	int width;
	int height;
	plutovg_surface_t *surface;
	plutovg_canvas_t *pvg;
	plutovg_path_t *path;
	bool has_point;			/* the path has a current point */
	bool is_bitmap_newer;		/* the surface must be read from the bitmap first */
	bool is_surface_newer;		/* the bitmap must be written from the surface */
	bool is_flush_scheduled;
	std::vector<canvas::State> states;	/* the last: the current one */
};

namespace canvas {

/* The contexts with a drawing, by canvas element (drawImage flushes its
 * source's) */
static std::map<dom_node *, qos_canvas *> &drawings()
{
	static std::map<dom_node *, qos_canvas *> map;
	return map;
}

static State &state_of(qos_canvas *c)
{
	return c->states.back();
}

static void release_surface(qos_canvas *c)
{
	if (c->path != nullptr) {
		plutovg_path_destroy(c->path);
		c->path = nullptr;
	}
	if (c->pvg != nullptr) {
		plutovg_canvas_destroy(c->pvg);
		c->pvg = nullptr;
	}
	if (c->surface != nullptr) {
		plutovg_surface_destroy(c->surface);
		c->surface = nullptr;
	}
}

static void redraw(qos_canvas *c)
{
	dom_node *node = reinterpret_cast<dom_node *>(c->priv->canvas);
	struct box *box = box_for_node(node);
	dom_document *document = nullptr;
	if (box == nullptr || dom_node_get_owner_document(node, &document) != DOM_NO_ERR || document == nullptr) {
		return;
	}
	html_content *page = nullptr;
	if (dom_node_get_user_data(document, corestring_dom___ns_key_html_content_data, &page) == DOM_NO_ERR &&
			page != nullptr) {
		html__redraw_a_box(page, box);
	}
	dom_node_unref(document);
}

/* Writes the surface into the bitmap */
static void write_bitmap(qos_canvas *c)
{
	if (!c->is_surface_newer || c->surface == nullptr || c->bitmap != c->priv->bitmap) {
		c->is_surface_newer = false;
		return;
	}
	const unsigned char *source = plutovg_surface_get_data(c->surface);
	int source_stride = plutovg_surface_get_stride(c->surface);
	unsigned char *target = guit->bitmap->get_buffer(c->bitmap);
	size_t target_stride = guit->bitmap->get_rowstride(c->bitmap);
	for (int y = 0; y < c->height; y++) {
		/* (one row at a time: the strides may differ) */
		plutovg_convert_argb_to_rgba(target + target_stride * y, source + source_stride * y, c->width, 1,
			source_stride);
	}
	guit->bitmap->modified(c->bitmap);
	c->is_surface_newer = false;
	redraw(c);
}

static void scheduled_flush(void *p)
{
	qos_canvas *c = static_cast<qos_canvas *>(p);
	c->is_flush_scheduled = false;
	write_bitmap(c);
}

/* The context's drawing, ready to draw on: made, for the bitmap now (a
 * new one: the canvas was resized, the state starts over), read from the
 * bitmap if that changed; NULL without a bitmap */
static qos_canvas *drawing_of(canvas_rendering_context2d_private_t *priv)
{
	if (priv->bitmap == nullptr || priv->width <= 0 || priv->height <= 0) {
		return nullptr;
	}
	qos_canvas *c = priv->qos;
	if (c == nullptr) {
		c = new qos_canvas();
		c->priv = priv;
		c->states.push_back(initial_state());
		priv->qos = c;
		drawings()[reinterpret_cast<dom_node *>(priv->canvas)] = c;
	}
	if (c->bitmap != priv->bitmap || c->surface == nullptr) {
		release_surface(c);
		c->bitmap = priv->bitmap;
		c->width = priv->width;
		c->height = priv->height;
		c->surface = plutovg_surface_create(c->width, c->height);
		if (c->surface == nullptr) {
			return nullptr;
		}
		c->pvg = plutovg_canvas_create(c->surface);
		c->path = plutovg_path_create();
		c->has_point = false;
		c->states.clear();
		c->states.push_back(initial_state());
		c->is_bitmap_newer = true;
		c->is_surface_newer = false;
	}
	if (c->is_bitmap_newer) {
		const unsigned char *source = guit->bitmap->get_buffer(c->bitmap);
		size_t source_stride = guit->bitmap->get_rowstride(c->bitmap);
		unsigned char *target = plutovg_surface_get_data(c->surface);
		int target_stride = plutovg_surface_get_stride(c->surface);
		for (int y = 0; y < c->height; y++) {
			plutovg_convert_rgba_to_argb(target + target_stride * y, source + source_stride * y, c->width, 1,
				target_stride);
		}
		c->is_bitmap_newer = false;
	}
	return c;
}

/* After drawing: the bitmap written soon */
static void drawn(qos_canvas *c)
{
	c->is_surface_newer = true;
	if (!c->is_flush_scheduled) {
		c->is_flush_scheduled = true;
		guit->misc->schedule(0, scheduled_flush, c);
	}
}

/* The context of this (a CanvasRenderingContext2D) */
static canvas_rendering_context2d_private_t *private_of_this(duk_context *ctx)
{
	duk_push_this(ctx);
	if (!dukky_instanceof(ctx, -1, PROTO_NAME(CANVASRENDERINGCONTEXT2D))) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a CanvasRenderingContext2D");
	}
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto priv = static_cast<canvas_rendering_context2d_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	if (priv == nullptr) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a CanvasRenderingContext2D");
	}
	return priv;
}

/* The drawing of this, NULL without one (a canvas without a bitmap) */
static qos_canvas *drawing_of_this(duk_context *ctx)
{
	return drawing_of(private_of_this(ctx));
}

/* Argument idx as a number, and whether all of first..first+count are
 * finite (the drawing methods do nothing otherwise) */
static bool are_finite(duk_context *ctx, duk_idx_t first, duk_idx_t count, float *values)
{
	for (duk_idx_t i = 0; i < count; i++) {
		double value = duk_to_number(ctx, first + i);
		if (!isfinite(value)) {
			return false;
		}
		values[i] = static_cast<float>(value);
	}
	return true;
}

/* --- colours --- */

static bool parse_hex(const std::string &hex, Color &color)
{
	unsigned int digits[8];
	size_t n = hex.size();
	if (n != 3 && n != 4 && n != 6 && n != 8) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		char ch = hex[i];
		if (ch >= '0' && ch <= '9') digits[i] = ch - '0';
		else if (ch >= 'a' && ch <= 'f') digits[i] = ch - 'a' + 10;
		else return false;
	}
	unsigned int r, g, b, a = 255;
	if (n <= 4) {
		r = digits[0] * 17;
		g = digits[1] * 17;
		b = digits[2] * 17;
		if (n == 4) a = digits[3] * 17;
	} else {
		r = digits[0] * 16 + digits[1];
		g = digits[2] * 16 + digits[3];
		b = digits[4] * 16 + digits[5];
		if (n == 8) a = digits[6] * 16 + digits[7];
	}
	color = Color{r / 255.f, g / 255.f, b / 255.f, a / 255.f};
	return true;
}

/* The arguments of a colour function: numbers with an optional unit (%,
 * deg, ...), separated by commas, spaces and a slash before the alpha */
struct Argument {
	float value;
	std::string unit;
};

static bool parse_arguments(const std::string &text, std::vector<Argument> &arguments, bool &has_slash)
{
	size_t i = 0;
	has_slash = false;
	while (i < text.size()) {
		char ch = text[i];
		if (ch == ' ' || ch == ',' || ch == '\t') {
			i++;
			continue;
		}
		if (ch == '/') {
			has_slash = true;
			i++;
			continue;
		}
		const char *start = text.c_str() + i;
		char *end = nullptr;
		float value = strtof(start, &end);
		if (end == start) {
			return false;
		}
		i += end - start;
		std::string unit;
		while (i < text.size() && (isalpha(static_cast<unsigned char>(text[i])) || text[i] == '%')) {
			unit += text[i++];
		}
		arguments.push_back(Argument{value, unit});
	}
	return true;
}

static float clamp01(float value)
{
	return value < 0 ? 0 : value > 1 ? 1 : value;
}

static float channel(const Argument &argument)
{
	return clamp01(argument.unit == "%" ? argument.value / 100.f : argument.value / 255.f);
}

static float alpha_of(const Argument &argument)
{
	return clamp01(argument.unit == "%" ? argument.value / 100.f : argument.value);
}

static float hue_to_rgb(float p, float q, float t)
{
	if (t < 0) t += 1;
	if (t > 1) t -= 1;
	if (t < 1.f / 6) return p + (q - p) * 6 * t;
	if (t < 1.f / 2) return q;
	if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
	return p;
}

/* A CSS colour (CSS Color: hex, rgb(a), hsl(a), named, transparent;
 * currentcolor is black here) */
static bool parse_color(const char *text, Color &color)
{
	std::string s;
	for (const char *p = text; *p != '\0'; p++) {
		s += static_cast<char>(tolower(static_cast<unsigned char>(*p)));
	}
	size_t first = s.find_first_not_of(" \t\n\r\f");
	size_t last = s.find_last_not_of(" \t\n\r\f");
	if (first == std::string::npos) {
		return false;
	}
	s = s.substr(first, last - first + 1);
	if (s == "transparent") {
		color = Color{0, 0, 0, 0};
		return true;
	}
	if (s == "currentcolor") {
		color = Color{0, 0, 0, 1};
		return true;
	}
	if (s[0] == '#') {
		return parse_hex(s.substr(1), color);
	}
	size_t open = s.find('(');
	if (open != std::string::npos) {
		if (s.back() != ')') {
			return false;
		}
		std::string name = s.substr(0, open);
		std::vector<Argument> arguments;
		bool has_slash = false;
		if (!parse_arguments(s.substr(open + 1, s.size() - open - 2), arguments, has_slash)) {
			return false;
		}
		if (arguments.size() != 3 && arguments.size() != 4) {
			return false;
		}
		float alpha = arguments.size() == 4 ? alpha_of(arguments[3]) : 1;
		if (name == "rgb" || name == "rgba") {
			color = Color{channel(arguments[0]), channel(arguments[1]), channel(arguments[2]), alpha};
			return true;
		}
		if (name == "hsl" || name == "hsla") {
			float hue = arguments[0].value;
			if (arguments[0].unit == "rad") hue = hue * 180.f / static_cast<float>(M_PI);
			else if (arguments[0].unit == "turn") hue *= 360;
			else if (arguments[0].unit == "grad") hue *= 0.9f;
			hue = fmodf(hue, 360);
			if (hue < 0) hue += 360;
			float saturation = clamp01(arguments[1].value / 100.f);
			float lightness = clamp01(arguments[2].value / 100.f);
			float q = lightness < 0.5f ? lightness * (1 + saturation)
				: lightness + saturation - lightness * saturation;
			float p = 2 * lightness - q;
			float h = hue / 360.f;
			color = Color{hue_to_rgb(p, q, h + 1.f / 3), hue_to_rgb(p, q, h), hue_to_rgb(p, q, h - 1.f / 3),
				alpha};
			return true;
		}
		return false;
	}
	for (char ch : s) {
		if (!isalpha(static_cast<unsigned char>(ch))) {
			return false;
		}
	}
	css_color named = 0;
	if (!nscss_parse_colour(s.c_str(), &named)) {
		return false;
	}
	color = Color{((named >> 16) & 0xff) / 255.f, ((named >> 8) & 0xff) / 255.f, (named & 0xff) / 255.f, 1};
	return true;
}

/* A colour as the canvas gives it back (HTML, "serialization of a
 * color"): #rrggbb when opaque, else rgba(r, g, b, a) */
static std::string serialize_color(const Color &color)
{
	int r = static_cast<int>(lroundf(color.r * 255));
	int g = static_cast<int>(lroundf(color.g * 255));
	int b = static_cast<int>(lroundf(color.b * 255));
	char text[64];
	if (color.a >= 1) {
		snprintf(text, sizeof(text), "#%02x%02x%02x", r, g, b);
	} else {
		/* the alpha with the fewest digits that give its byte back */
		int byte = static_cast<int>(lroundf(color.a * 255));
		char alpha[16];
		snprintf(alpha, sizeof(alpha), "%.2g", byte / 255.0);
		if (static_cast<int>(lround(atof(alpha) * 255)) != byte) {
			snprintf(alpha, sizeof(alpha), "%.3g", byte / 255.0);
		}
		snprintf(text, sizeof(text), "rgba(%d, %d, %d, %s)", r, g, b, alpha);
	}
	return text;
}

/* --- the styles --- */

static bool is_gradient(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_object(ctx, idx)) {
		return false;
	}
	duk_get_prop_string(ctx, idx, GRADIENT_KIND);
	bool result = duk_is_string(ctx, -1);
	duk_pop(ctx);
	return result;
}

/* Sets the fill or stroke style to argument 0 (an invalid one ignored) */
static duk_ret_t set_style(duk_context *ctx, bool is_fill)
{
	qos_canvas *c = drawing_of_this(ctx);
	bool is_gradient_style = is_gradient(ctx, 0);
	Color color = {0, 0, 0, 1};
	if (!is_gradient_style) {
		if (!duk_is_string(ctx, 0) || !parse_color(duk_get_string(ctx, 0), color)) {
			return 0;
		}
	}
	duk_push_this(ctx);
	if (is_gradient_style) {
		duk_dup(ctx, 0);
	} else {
		std::string text = serialize_color(color);
		duk_push_lstring(ctx, text.data(), text.size());
	}
	duk_put_prop_string(ctx, -2, is_fill ? FILL_STYLE : STROKE_STYLE);
	if (c != nullptr) {
		State &state = state_of(c);
		(is_fill ? state.fill_color : state.stroke_color) = color;
		(is_fill ? state.is_fill_gradient : state.is_stroke_gradient) = is_gradient_style;
	}
	return 0;
}

static duk_ret_t get_style(duk_context *ctx, bool is_fill)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, is_fill ? FILL_STYLE : STROKE_STYLE);
	if (duk_is_undefined(ctx, -1)) {
		duk_pop(ctx);
		duk_push_string(ctx, "#000000");
	}
	return 1;
}

static duk_ret_t fill_style_get(duk_context *ctx) { return get_style(ctx, true); }
static duk_ret_t fill_style_set(duk_context *ctx) { return set_style(ctx, true); }
static duk_ret_t stroke_style_get(duk_context *ctx) { return get_style(ctx, false); }
static duk_ret_t stroke_style_set(duk_context *ctx) { return set_style(ctx, false); }

/* Sets the PlutoVG canvas's paint: the fill or stroke style; a gradient's
 * coordinates mapped by gradient_matrix */
static void apply_paint(duk_context *ctx, qos_canvas *c, bool is_fill, const plutovg_matrix_t *gradient_matrix)
{
	State &state = state_of(c);
	plutovg_canvas_set_opacity(c->pvg, state.alpha);
	plutovg_canvas_set_operator(c->pvg, state.op);
	if (!(is_fill ? state.is_fill_gradient : state.is_stroke_gradient)) {
		const Color &color = is_fill ? state.fill_color : state.stroke_color;
		plutovg_canvas_set_rgba(c->pvg, color.r, color.g, color.b, color.a);
		return;
	}
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, is_fill ? FILL_STYLE : STROKE_STYLE);
	duk_get_prop_string(ctx, -1, GRADIENT_KIND);
	bool is_radial = strcmp(duk_get_string(ctx, -1), "radial") == 0;
	duk_pop(ctx);
	float points[6] = {0, 0, 0, 0, 0, 0};
	duk_get_prop_string(ctx, -1, GRADIENT_POINTS);
	for (int i = 0; i < (is_radial ? 6 : 4); i++) {
		duk_get_prop_index(ctx, -1, i);
		points[i] = static_cast<float>(duk_to_number(ctx, -1));
		duk_pop(ctx);
	}
	duk_pop(ctx);
	std::vector<plutovg_gradient_stop_t> stops;
	duk_get_prop_string(ctx, -1, GRADIENT_STOPS);
	duk_size_t count = duk_get_length(ctx, -1);
	for (duk_size_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, -1, i);
		float values[5];
		for (int k = 0; k < 5; k++) {
			duk_get_prop_index(ctx, -1, k);
			values[k] = static_cast<float>(duk_to_number(ctx, -1));
			duk_pop(ctx);
		}
		duk_pop(ctx);
		plutovg_gradient_stop_t stop;
		stop.offset = values[0];
		stop.color.r = values[1];
		stop.color.g = values[2];
		stop.color.b = values[3];
		stop.color.a = values[4];
		stops.push_back(stop);
	}
	duk_pop_3(ctx);
	/* in the order of their offsets, those at one offset as added */
	std::stable_sort(stops.begin(), stops.end(),
		[](const plutovg_gradient_stop_t &a, const plutovg_gradient_stop_t &b) { return a.offset < b.offset; });
	if (stops.empty()) {
		/* (no stops: transparent black) */
		plutovg_canvas_set_rgba(c->pvg, 0, 0, 0, 0);
		return;
	}
	if (is_radial) {
		/* PlutoVG's c is the end circle, f the start */
		plutovg_canvas_set_radial_gradient(c->pvg, points[3], points[4], points[5], points[0], points[1],
			points[2], PLUTOVG_SPREAD_METHOD_PAD, stops.data(), static_cast<int>(stops.size()),
			gradient_matrix);
	} else {
		plutovg_canvas_set_linear_gradient(c->pvg, points[0], points[1], points[2], points[3],
			PLUTOVG_SPREAD_METHOD_PAD, stops.data(), static_cast<int>(stops.size()), gradient_matrix);
	}
}

/* createLinearGradient(x0, y0, x1, y1), createRadialGradient(x0, y0, r0,
 * x1, y1, r1) */
static duk_ret_t create_gradient(duk_context *ctx, bool is_radial)
{
	int count = is_radial ? 6 : 4;
	float values[6];
	for (int i = 0; i < count; i++) {
		double value = duk_to_number(ctx, i);
		if (!isfinite(value)) {
			return duk_error(ctx, DUK_ERR_TYPE_ERROR, "the gradient's numbers must be finite");
		}
		values[i] = static_cast<float>(value);
	}
	if (is_radial && (values[2] < 0 || values[5] < 0)) {
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "a radius is negative");
	}
	duk_push_object(ctx);
	duk_get_global_string(ctx, GRADIENT_PROTOTYPE);
	duk_set_prototype(ctx, -2);
	duk_push_string(ctx, is_radial ? "radial" : "linear");
	duk_put_prop_string(ctx, -2, GRADIENT_KIND);
	duk_push_array(ctx);
	for (int i = 0; i < count; i++) {
		duk_push_number(ctx, values[i]);
		duk_put_prop_index(ctx, -2, i);
	}
	duk_put_prop_string(ctx, -2, GRADIENT_POINTS);
	duk_push_array(ctx);
	duk_put_prop_string(ctx, -2, GRADIENT_STOPS);
	return 1;
}

static duk_ret_t create_linear_gradient(duk_context *ctx) { return create_gradient(ctx, false); }
static duk_ret_t create_radial_gradient(duk_context *ctx) { return create_gradient(ctx, true); }

/* CanvasGradient's addColorStop(offset, color) */
static duk_ret_t add_color_stop(duk_context *ctx)
{
	double offset = duk_to_number(ctx, 0);
	if (!(offset >= 0 && offset <= 1)) {
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "the offset is outside 0 to 1");
	}
	Color color;
	if (!parse_color(duk_to_string(ctx, 1), color)) {
		return dukky_throw_dom_exception(ctx, "SyntaxError", "the colour doesn't parse");
	}
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, GRADIENT_STOPS);
	if (!duk_is_array(ctx, -1)) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a CanvasGradient");
	}
	duk_push_array(ctx);
	const float values[5] = {static_cast<float>(offset), color.r, color.g, color.b, color.a};
	for (int k = 0; k < 5; k++) {
		duk_push_number(ctx, values[k]);
		duk_put_prop_index(ctx, -2, k);
	}
	duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(duk_get_length(ctx, -2)));
	return 0;
}

/* --- the state --- */

static duk_ret_t save(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c == nullptr) {
		return 0;
	}
	c->states.push_back(state_of(c));
	plutovg_canvas_save(c->pvg);
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, STYLE_STACK);
	if (!duk_is_array(ctx, -1)) {
		duk_pop(ctx);
		duk_push_array(ctx);
		duk_dup(ctx, -1);
		duk_put_prop_string(ctx, -3, STYLE_STACK);
	}
	duk_push_array(ctx);
	duk_get_prop_string(ctx, -3, FILL_STYLE);
	duk_put_prop_index(ctx, -2, 0);
	duk_get_prop_string(ctx, -3, STROKE_STYLE);
	duk_put_prop_index(ctx, -2, 1);
	duk_put_prop_index(ctx, -2, static_cast<duk_uarridx_t>(duk_get_length(ctx, -2)));
	return 0;
}

static duk_ret_t restore(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c == nullptr || c->states.size() < 2) {
		return 0;
	}
	c->states.pop_back();
	plutovg_canvas_restore(c->pvg);
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, STYLE_STACK);
	duk_size_t depth = duk_is_array(ctx, -1) ? duk_get_length(ctx, -1) : 0;
	if (depth == 0) {
		return 0;
	}
	duk_get_prop_index(ctx, -1, static_cast<duk_uarridx_t>(depth - 1));
	duk_get_prop_index(ctx, -1, 0);
	duk_put_prop_string(ctx, -4, FILL_STYLE);
	duk_get_prop_index(ctx, -1, 1);
	duk_put_prop_string(ctx, -4, STROKE_STYLE);
	duk_pop(ctx);
	duk_push_number(ctx, static_cast<double>(depth - 1));
	duk_put_prop_string(ctx, -2, "length");
	return 0;
}

static duk_ret_t global_alpha_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_number(ctx, c != nullptr ? state_of(c).alpha : 1);
	return 1;
}

static duk_ret_t global_alpha_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	double value = duk_to_number(ctx, 0);
	if (c != nullptr && value >= 0 && value <= 1) {
		state_of(c).alpha = static_cast<float>(value);
	}
	return 0;
}

static duk_ret_t composite_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_string(ctx, c != nullptr ? state_of(c).op_name.c_str() : "source-over");
	return 1;
}

static duk_ret_t composite_set(duk_context *ctx)
{
	static const struct {
		const char *name;
		plutovg_operator_t op;
	} operators[] = {
		{"source-over", PLUTOVG_OPERATOR_SRC_OVER}, {"source-in", PLUTOVG_OPERATOR_SRC_IN},
		{"source-out", PLUTOVG_OPERATOR_SRC_OUT}, {"source-atop", PLUTOVG_OPERATOR_SRC_ATOP},
		{"destination-over", PLUTOVG_OPERATOR_DST_OVER}, {"destination-in", PLUTOVG_OPERATOR_DST_IN},
		{"destination-out", PLUTOVG_OPERATOR_DST_OUT}, {"destination-atop", PLUTOVG_OPERATOR_DST_ATOP},
		{"xor", PLUTOVG_OPERATOR_XOR}, {"copy", PLUTOVG_OPERATOR_SRC},
	};
	qos_canvas *c = drawing_of_this(ctx);
	const char *name = duk_to_string(ctx, 0);
	for (const auto &entry : operators) {
		if (c != nullptr && strcmp(name, entry.name) == 0) {
			state_of(c).op = entry.op;
			state_of(c).op_name = entry.name;
		}
	}
	return 0;
}

static duk_ret_t line_width_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_number(ctx, c != nullptr ? state_of(c).line_width : 1);
	return 1;
}

static duk_ret_t line_width_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	double value = duk_to_number(ctx, 0);
	if (c != nullptr && isfinite(value) && value > 0) {
		state_of(c).line_width = static_cast<float>(value);
	}
	return 0;
}

static duk_ret_t miter_limit_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_number(ctx, c != nullptr ? state_of(c).miter_limit : 10);
	return 1;
}

static duk_ret_t miter_limit_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	double value = duk_to_number(ctx, 0);
	if (c != nullptr && isfinite(value) && value > 0) {
		state_of(c).miter_limit = static_cast<float>(value);
	}
	return 0;
}

static duk_ret_t line_cap_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	plutovg_line_cap_t cap = c != nullptr ? state_of(c).line_cap : PLUTOVG_LINE_CAP_BUTT;
	duk_push_string(ctx, cap == PLUTOVG_LINE_CAP_ROUND ? "round" : cap == PLUTOVG_LINE_CAP_SQUARE ? "square" : "butt");
	return 1;
}

static duk_ret_t line_cap_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	const char *name = duk_to_string(ctx, 0);
	if (c == nullptr) return 0;
	if (strcmp(name, "butt") == 0) state_of(c).line_cap = PLUTOVG_LINE_CAP_BUTT;
	else if (strcmp(name, "round") == 0) state_of(c).line_cap = PLUTOVG_LINE_CAP_ROUND;
	else if (strcmp(name, "square") == 0) state_of(c).line_cap = PLUTOVG_LINE_CAP_SQUARE;
	return 0;
}

static duk_ret_t line_join_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	plutovg_line_join_t join = c != nullptr ? state_of(c).line_join : PLUTOVG_LINE_JOIN_MITER;
	duk_push_string(ctx, join == PLUTOVG_LINE_JOIN_ROUND ? "round" : join == PLUTOVG_LINE_JOIN_BEVEL ? "bevel" : "miter");
	return 1;
}

static duk_ret_t line_join_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	const char *name = duk_to_string(ctx, 0);
	if (c == nullptr) return 0;
	if (strcmp(name, "miter") == 0) state_of(c).line_join = PLUTOVG_LINE_JOIN_MITER;
	else if (strcmp(name, "round") == 0) state_of(c).line_join = PLUTOVG_LINE_JOIN_ROUND;
	else if (strcmp(name, "bevel") == 0) state_of(c).line_join = PLUTOVG_LINE_JOIN_BEVEL;
	return 0;
}

/* setLineDash(segments): ignored with a negative or infinite one; an odd
 * number repeated */
static duk_ret_t set_line_dash(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c == nullptr || !duk_is_object(ctx, 0)) {
		return 0;
	}
	std::vector<float> dashes;
	duk_size_t count = duk_get_length(ctx, 0);
	for (duk_size_t i = 0; i < count; i++) {
		duk_get_prop_index(ctx, 0, i);
		double value = duk_to_number(ctx, -1);
		duk_pop(ctx);
		if (!isfinite(value) || value < 0) {
			return 0;
		}
		dashes.push_back(static_cast<float>(value));
	}
	if (dashes.size() % 2 == 1) {
		std::vector<float> twice = dashes;
		twice.insert(twice.end(), dashes.begin(), dashes.end());
		dashes = twice;
	}
	state_of(c).dashes = dashes;
	return 0;
}

static duk_ret_t get_line_dash(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_array(ctx);
	if (c != nullptr) {
		duk_uarridx_t i = 0;
		for (float dash : state_of(c).dashes) {
			duk_push_number(ctx, dash);
			duk_put_prop_index(ctx, -2, i++);
		}
	}
	return 1;
}

static duk_ret_t dash_offset_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_number(ctx, c != nullptr ? state_of(c).dash_offset : 0);
	return 1;
}

static duk_ret_t dash_offset_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	double value = duk_to_number(ctx, 0);
	if (c != nullptr && isfinite(value)) {
		state_of(c).dash_offset = static_cast<float>(value);
	}
	return 0;
}

/* --- fonts --- */

/* font (CSS's shorthand): [style] [variant] [weight] [stretch] size[/line-height] families */
static bool parse_font(const std::string &text, State &state)
{
	std::vector<std::string> words;
	std::string word;
	char quote = 0;
	for (char ch : text) {
		if (quote != 0) {
			word += ch;
			if (ch == quote) quote = 0;
		} else if (ch == '"' || ch == '\'') {
			quote = ch;
			word += ch;
		} else if (ch == ' ' || ch == '\t') {
			if (!word.empty()) words.push_back(word);
			word.clear();
		} else {
			word += ch;
		}
	}
	if (!word.empty()) words.push_back(word);
	bool is_bold = false;
	bool is_italic = false;
	size_t i = 0;
	float size = -1;
	for (; i < words.size(); i++) {
		std::string w = words[i];
		std::transform(w.begin(), w.end(), w.begin(), [](unsigned char ch) { return tolower(ch); });
		if (w == "italic" || w == "oblique") { is_italic = true; continue; }
		if (w == "bold" || w == "bolder") { is_bold = true; continue; }
		if (w == "normal" || w == "small-caps" || w == "lighter" || w.find("condensed") != std::string::npos ||
				w.find("expanded") != std::string::npos) {
			continue;
		}
		char *end = nullptr;
		float number = strtof(w.c_str(), &end);
		if (end == w.c_str()) {
			return false;
		}
		std::string unit(end);
		size_t slash = unit.find('/');
		if (slash != std::string::npos) unit = unit.substr(0, slash);
		if (unit.empty() && *end == '\0' && number >= 100 && number <= 1000) {
			/* a weight */
			is_bold = number >= 600;
			continue;
		}
		if (unit == "px") size = number;
		else if (unit == "pt") size = number * 4.f / 3.f;
		else if (unit == "pc") size = number * 16;
		else if (unit == "em" || unit == "rem") size = number * 16;
		else if (unit == "%") size = number * 16 / 100.f;
		else if (unit == "in") size = number * 96;
		else if (unit == "cm") size = number * 96 / 2.54f;
		else if (unit == "mm") size = number * 96 / 25.4f;
		else return false;
		i++;
		break;
	}
	if (size < 0 || i >= words.size()) {
		return false;
	}
	/* the families: the first generic one, or a monospace font's name */
	std::string families;
	for (; i < words.size(); i++) {
		families += words[i];
		families += ' ';
	}
	std::transform(families.begin(), families.end(), families.begin(), [](unsigned char ch) { return tolower(ch); });
	enum font_files_family family = FONT_FILES_SANS_SERIF;
	static const char *const monospaced[] = {
		"monospace", "mono", "consolas", "courier", "menlo", "monaco", "fixed",
	};
	bool is_family_found = false;
	size_t start = 0;
	while (start < families.size() && !is_family_found) {
		size_t comma = families.find(',', start);
		std::string name = families.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
		start = comma == std::string::npos ? families.size() : comma + 1;
		for (const char *mono : monospaced) {
			if (name.find(mono) != std::string::npos) {
				family = FONT_FILES_MONOSPACE;
				is_family_found = true;
			}
		}
		if (!is_family_found && name.find("sans-serif") != std::string::npos) {
			is_family_found = true;
		} else if (!is_family_found && name.find("serif") != std::string::npos) {
			family = FONT_FILES_SERIF;
			is_family_found = true;
		}
	}
	state.family = family;
	state.is_bold = is_bold;
	state.is_italic = is_italic;
	state.font_size = size;
	state.font = text;
	return true;
}

/* The font face of a state (loaded once a file) */
static plutovg_font_face_t *face_of(const State &state)
{
	static std::map<std::string, plutovg_font_face_t *> faces;
	const char *file = font_files_get(state.family, state.is_bold, state.is_italic);
	if (file == nullptr) {
		return nullptr;
	}
	auto found = faces.find(file);
	if (found != faces.end()) {
		return found->second;
	}
	plutovg_font_face_t *face = plutovg_font_face_load_from_file(file, 0);
	faces[file] = face;
	return face;
}

static duk_ret_t font_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_string(ctx, c != nullptr ? state_of(c).font.c_str() : "10px sans-serif");
	return 1;
}

static duk_ret_t font_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		parse_font(duk_to_string(ctx, 0), state_of(c));
	}
	return 0;
}

static duk_ret_t text_align_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_string(ctx, c != nullptr ? state_of(c).text_align.c_str() : "start");
	return 1;
}

static duk_ret_t text_align_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	std::string value = duk_to_string(ctx, 0);
	if (c != nullptr && (value == "start" || value == "end" || value == "left" || value == "right" ||
			value == "center")) {
		state_of(c).text_align = value;
	}
	return 0;
}

static duk_ret_t text_baseline_get(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_push_string(ctx, c != nullptr ? state_of(c).text_baseline.c_str() : "alphabetic");
	return 1;
}

static duk_ret_t text_baseline_set(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	std::string value = duk_to_string(ctx, 0);
	if (c != nullptr && (value == "top" || value == "hanging" || value == "middle" || value == "alphabetic" ||
			value == "ideographic" || value == "bottom")) {
		state_of(c).text_baseline = value;
	}
	return 0;
}

/* --- transforms --- */

/* outer after inner: p -> outer(inner(p)) */
static plutovg_matrix_t compose(const plutovg_matrix_t &outer, const plutovg_matrix_t &inner)
{
	plutovg_matrix_t r;
	r.a = outer.a * inner.a + outer.c * inner.b;
	r.b = outer.b * inner.a + outer.d * inner.b;
	r.c = outer.a * inner.c + outer.c * inner.d;
	r.d = outer.b * inner.c + outer.d * inner.d;
	r.e = outer.a * inner.e + outer.c * inner.f + outer.e;
	r.f = outer.b * inner.e + outer.d * inner.f + outer.f;
	return r;
}

static void transform_by(qos_canvas *c, const plutovg_matrix_t &m)
{
	state_of(c).matrix = compose(state_of(c).matrix, m);
}

static duk_ret_t scale(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[2];
	if (c != nullptr && are_finite(ctx, 0, 2, v)) {
		plutovg_matrix_t m = {v[0], 0, 0, v[1], 0, 0};
		transform_by(c, m);
	}
	return 0;
}

static duk_ret_t rotate(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[1];
	if (c != nullptr && are_finite(ctx, 0, 1, v)) {
		float cosine = cosf(v[0]), sine = sinf(v[0]);
		plutovg_matrix_t m = {cosine, sine, -sine, cosine, 0, 0};
		transform_by(c, m);
	}
	return 0;
}

static duk_ret_t translate(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[2];
	if (c != nullptr && are_finite(ctx, 0, 2, v)) {
		plutovg_matrix_t m = {1, 0, 0, 1, v[0], v[1]};
		transform_by(c, m);
	}
	return 0;
}

static duk_ret_t transform(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[6];
	if (c != nullptr && are_finite(ctx, 0, 6, v)) {
		plutovg_matrix_t m = {v[0], v[1], v[2], v[3], v[4], v[5]};
		transform_by(c, m);
	}
	return 0;
}

/* setTransform(a, b, c, d, e, f), setTransform(matrix) and setTransform()
 * (the identity) */
static duk_ret_t set_transform(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c == nullptr) {
		return 0;
	}
	float v[6] = {1, 0, 0, 1, 0, 0};
	if (duk_get_top(ctx) >= 6) {
		if (!are_finite(ctx, 0, 6, v)) {
			return 0;
		}
	} else if (duk_is_object(ctx, 0)) {
		static const char *const names[] = {"a", "b", "c", "d", "e", "f"};
		for (int i = 0; i < 6; i++) {
			duk_get_prop_string(ctx, 0, names[i]);
			if (!duk_is_undefined(ctx, -1)) {
				v[i] = static_cast<float>(duk_to_number(ctx, -1));
			}
			duk_pop(ctx);
		}
	}
	state_of(c).matrix = plutovg_matrix_t{v[0], v[1], v[2], v[3], v[4], v[5]};
	return 0;
}

static duk_ret_t reset_transform(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		plutovg_matrix_init_identity(&state_of(c).matrix);
	}
	return 0;
}

/* --- paths --- */

static plutovg_point_t mapped(qos_canvas *c, float x, float y)
{
	plutovg_point_t point = {x, y};
	plutovg_point_t result;
	plutovg_matrix_map_point(&state_of(c).matrix, &point, &result);
	return result;
}

static void move_to_point(qos_canvas *c, float x, float y)
{
	plutovg_point_t p = mapped(c, x, y);
	plutovg_path_move_to(c->path, p.x, p.y);
	c->has_point = true;
}

static void line_to_point(qos_canvas *c, float x, float y)
{
	plutovg_point_t p = mapped(c, x, y);
	if (c->has_point) {
		plutovg_path_line_to(c->path, p.x, p.y);
	} else {
		plutovg_path_move_to(c->path, p.x, p.y);
		c->has_point = true;
	}
}

/* Adds a path made in user coordinates (its first point joined to the
 * current one by a line if there is one), mapped by the matrix and then
 * extra (applied first) */
static void add_user_path(qos_canvas *c, const plutovg_path_t *user, const plutovg_matrix_t &extra)
{
	plutovg_matrix_t m = compose(state_of(c).matrix, extra);
	plutovg_path_iterator_t it;
	plutovg_path_iterator_init(&it, user);
	bool is_first = true;
	while (plutovg_path_iterator_has_next(&it)) {
		plutovg_point_t points[3];
		plutovg_path_command_t command = plutovg_path_iterator_next(&it, points);
		plutovg_point_t q[3];
		plutovg_matrix_map_points(&m, points, q, 3);
		switch (command) {
		case PLUTOVG_PATH_COMMAND_MOVE_TO:
			if (is_first && c->has_point) {
				plutovg_path_line_to(c->path, q[0].x, q[0].y);
			} else {
				plutovg_path_move_to(c->path, q[0].x, q[0].y);
			}
			break;
		case PLUTOVG_PATH_COMMAND_LINE_TO:
			plutovg_path_line_to(c->path, q[0].x, q[0].y);
			break;
		case PLUTOVG_PATH_COMMAND_CUBIC_TO:
			plutovg_path_cubic_to(c->path, q[0].x, q[0].y, q[1].x, q[1].y, q[2].x, q[2].y);
			break;
		case PLUTOVG_PATH_COMMAND_CLOSE:
			plutovg_path_close(c->path);
			break;
		}
		is_first = false;
		c->has_point = true;
	}
}

static duk_ret_t begin_path(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		plutovg_path_reset(c->path);
		c->has_point = false;
	}
	return 0;
}

static duk_ret_t close_path(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr && c->has_point) {
		plutovg_path_close(c->path);
	}
	return 0;
}

static duk_ret_t move_to(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[2];
	if (c != nullptr && are_finite(ctx, 0, 2, v)) {
		move_to_point(c, v[0], v[1]);
	}
	return 0;
}

static duk_ret_t line_to(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[2];
	if (c != nullptr && are_finite(ctx, 0, 2, v)) {
		line_to_point(c, v[0], v[1]);
	}
	return 0;
}

static duk_ret_t quadratic_curve_to(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c != nullptr && are_finite(ctx, 0, 4, v)) {
		if (!c->has_point) move_to_point(c, v[0], v[1]);
		plutovg_point_t p1 = mapped(c, v[0], v[1]), p2 = mapped(c, v[2], v[3]);
		plutovg_path_quad_to(c->path, p1.x, p1.y, p2.x, p2.y);
	}
	return 0;
}

static duk_ret_t bezier_curve_to(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[6];
	if (c != nullptr && are_finite(ctx, 0, 6, v)) {
		if (!c->has_point) move_to_point(c, v[0], v[1]);
		plutovg_point_t p1 = mapped(c, v[0], v[1]), p2 = mapped(c, v[2], v[3]), p3 = mapped(c, v[4], v[5]);
		plutovg_path_cubic_to(c->path, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y);
	}
	return 0;
}

static const plutovg_matrix_t IDENTITY = {1, 0, 0, 1, 0, 0};

/* arc(x, y, radius, start, end, counterclockwise) */
static duk_ret_t arc(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[5];
	if (c == nullptr || !are_finite(ctx, 0, 5, v)) {
		return 0;
	}
	if (v[2] < 0) {
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "the radius is negative");
	}
	plutovg_path_t *user = plutovg_path_create();
	plutovg_path_add_arc(user, v[0], v[1], v[2], v[3], v[4], duk_to_boolean(ctx, 5));
	add_user_path(c, user, IDENTITY);
	plutovg_path_destroy(user);
	return 0;
}

/* ellipse(x, y, radiusX, radiusY, rotation, start, end, counterclockwise) */
static duk_ret_t ellipse(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[7];
	if (c == nullptr || !are_finite(ctx, 0, 7, v)) {
		return 0;
	}
	if (v[2] < 0 || v[3] < 0) {
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "a radius is negative");
	}
	plutovg_path_t *user = plutovg_path_create();
	plutovg_path_add_arc(user, 0, 0, 1, v[5], v[6], duk_to_boolean(ctx, 7));
	float cosine = cosf(v[4]), sine = sinf(v[4]);
	plutovg_matrix_t placed = compose(plutovg_matrix_t{cosine, sine, -sine, cosine, v[0], v[1]},
		plutovg_matrix_t{v[2], 0, 0, v[3], 0, 0});
	add_user_path(c, user, placed);
	plutovg_path_destroy(user);
	return 0;
}

/* arcTo(x1, y1, x2, y2, radius): the arc of that radius touching the lines
 * from the current point to (x1, y1) and on to (x2, y2) */
static duk_ret_t arc_to(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[5];
	if (c == nullptr || !are_finite(ctx, 0, 5, v)) {
		return 0;
	}
	if (v[4] < 0) {
		return dukky_throw_dom_exception(ctx, "IndexSizeError", "the radius is negative");
	}
	if (!c->has_point) {
		move_to_point(c, v[0], v[1]);
	}
	/* the current point in user coordinates */
	float cx = 0, cy = 0;
	plutovg_path_get_current_point(c->path, &cx, &cy);
	plutovg_matrix_t inverse;
	if (!plutovg_matrix_invert(&state_of(c).matrix, &inverse)) {
		return 0;
	}
	plutovg_point_t device = {cx, cy}, p0;
	plutovg_matrix_map_point(&inverse, &device, &p0);
	float x1 = v[0], y1 = v[1], x2 = v[2], y2 = v[3], r = v[4];
	float d0x = p0.x - x1, d0y = p0.y - y1, d2x = x2 - x1, d2y = y2 - y1;
	float l0 = hypotf(d0x, d0y), l2 = hypotf(d2x, d2y);
	float cross = d0x * d2y - d0y * d2x;
	if (l0 == 0 || l2 == 0 || r == 0 || fabsf(cross) < 1e-6f * l0 * l2) {
		line_to_point(c, x1, y1);
		return 0;
	}
	/* the half angle between the lines, the tangent points' distance */
	float cosine = (d0x * d2x + d0y * d2y) / (l0 * l2);
	float half = acosf(std::max(-1.f, std::min(1.f, cosine))) / 2;
	float distance = r / tanf(half);
	float t0x = x1 + d0x / l0 * distance, t0y = y1 + d0y / l0 * distance;
	float t2x = x1 + d2x / l2 * distance, t2y = y1 + d2y / l2 * distance;
	/* the centre: along the bisector, r / sin(half) from (x1, y1) */
	float bx = d0x / l0 + d2x / l2, by = d0y / l0 + d2y / l2;
	float bl = hypotf(bx, by);
	float centre_distance = r / sinf(half);
	float ox = x1 + bx / bl * centre_distance, oy = y1 + by / bl * centre_distance;
	float a0 = atan2f(t0y - oy, t0x - ox), a1 = atan2f(t2y - oy, t2x - ox);
	bool ccw = cross > 0;
	line_to_point(c, t0x, t0y);
	plutovg_path_t *user = plutovg_path_create();
	plutovg_path_add_arc(user, ox, oy, r, a0, a1, ccw);
	add_user_path(c, user, IDENTITY);
	plutovg_path_destroy(user);
	return 0;
}

static void add_rect(qos_canvas *c, float x, float y, float w, float h)
{
	move_to_point(c, x, y);
	line_to_point(c, x + w, y);
	line_to_point(c, x + w, y + h);
	line_to_point(c, x, y + h);
	plutovg_path_close(c->path);
	move_to_point(c, x, y);
}

static duk_ret_t path_rect(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c != nullptr && are_finite(ctx, 0, 4, v)) {
		add_rect(c, v[0], v[1], v[2], v[3]);
	}
	return 0;
}

/* roundRect(x, y, w, h, radii): radii a number or a list of one to four
 * (numbers or {x, y}: their x) */
static duk_ret_t round_rect(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c == nullptr || !are_finite(ctx, 0, 4, v)) {
		return 0;
	}
	std::vector<float> radii;
	if (duk_is_array(ctx, 4)) {
		duk_size_t count = duk_get_length(ctx, 4);
		for (duk_size_t i = 0; i < count; i++) {
			duk_get_prop_index(ctx, 4, i);
			if (duk_is_object(ctx, -1)) {
				duk_get_prop_string(ctx, -1, "x");
				radii.push_back(static_cast<float>(duk_to_number(ctx, -1)));
				duk_pop(ctx);
			} else {
				radii.push_back(static_cast<float>(duk_to_number(ctx, -1)));
			}
			duk_pop(ctx);
		}
	} else if (!duk_is_undefined(ctx, 4)) {
		radii.push_back(static_cast<float>(duk_to_number(ctx, 4)));
	} else {
		radii.push_back(0);
	}
	if (radii.empty() || radii.size() > 4) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "roundRect: one to four radii");
	}
	for (float radius : radii) {
		if (!isfinite(radius)) return 0;
		if (radius < 0) return duk_error(ctx, DUK_ERR_RANGE_ERROR, "roundRect: a radius is negative");
	}
	/* top-left, top-right, bottom-right, bottom-left */
	float corner[4];
	switch (radii.size()) {
	case 1: corner[0] = corner[1] = corner[2] = corner[3] = radii[0]; break;
	case 2: corner[0] = corner[2] = radii[0]; corner[1] = corner[3] = radii[1]; break;
	case 3: corner[0] = radii[0]; corner[1] = corner[3] = radii[1]; corner[2] = radii[2]; break;
	default: for (int i = 0; i < 4; i++) corner[i] = radii[i]; break;
	}
	float x = v[0], y = v[1], w = v[2], h = v[3];
	/* scaled down to fit (CSS's rule) */
	float aw = fabsf(w), ah = fabsf(h);
	float factor = 1;
	float sums[4] = {corner[0] + corner[1], corner[2] + corner[3], corner[0] + corner[3], corner[1] + corner[2]};
	float sides[4] = {aw, aw, ah, ah};
	for (int i = 0; i < 4; i++) {
		if (sums[i] > 0 && sides[i] / sums[i] < factor) factor = sides[i] / sums[i];
	}
	for (float &r : corner) r *= factor;
	float sx = w < 0 ? -1 : 1, sy = h < 0 ? -1 : 1;
	plutovg_path_t *user = plutovg_path_create();
	plutovg_path_move_to(user, x + corner[0] * sx, y);
	plutovg_path_line_to(user, x + w - corner[1] * sx, y);
	if (corner[1] > 0) plutovg_path_add_arc(user, x + w - corner[1] * sx, y + corner[1] * sy, corner[1],
		-static_cast<float>(M_PI) / 2, 0, false);
	plutovg_path_line_to(user, x + w, y + h - corner[2] * sy);
	if (corner[2] > 0) plutovg_path_add_arc(user, x + w - corner[2] * sx, y + h - corner[2] * sy, corner[2], 0,
		static_cast<float>(M_PI) / 2, false);
	plutovg_path_line_to(user, x + corner[3] * sx, y + h);
	if (corner[3] > 0) plutovg_path_add_arc(user, x + corner[3] * sx, y + h - corner[3] * sy, corner[3],
		static_cast<float>(M_PI) / 2, static_cast<float>(M_PI), false);
	plutovg_path_line_to(user, x, y + corner[0] * sy);
	if (corner[0] > 0) plutovg_path_add_arc(user, x + corner[0] * sx, y + corner[0] * sy, corner[0],
		static_cast<float>(M_PI), static_cast<float>(M_PI) * 1.5f, false);
	plutovg_path_close(user);
	/* (a new subpath, not joined to the current point) */
	c->has_point = false;
	add_user_path(c, user, IDENTITY);
	plutovg_path_destroy(user);
	move_to_point(c, x, y);
	return 0;
}

/* --- drawing --- */

static plutovg_fill_rule_t fill_rule_of(duk_context *ctx, duk_idx_t idx)
{
	return duk_is_string(ctx, idx) && strcmp(duk_get_string(ctx, idx), "evenodd") == 0
		? PLUTOVG_FILL_RULE_EVEN_ODD : PLUTOVG_FILL_RULE_NON_ZERO;
}

/* Fills a path in surface coordinates with the fill style */
static void fill_device_path(duk_context *ctx, qos_canvas *c, const plutovg_path_t *path, plutovg_fill_rule_t rule)
{
	plutovg_canvas_set_matrix(c->pvg, &IDENTITY);
	plutovg_canvas_set_fill_rule(c->pvg, rule);
	apply_paint(ctx, c, true, &state_of(c).matrix);
	plutovg_canvas_fill_path(c->pvg, path);
	drawn(c);
}

/* Strokes a path in surface coordinates with the stroke style: the line's
 * width and dashes are in user coordinates (the path mapped back) */
static void stroke_device_path(duk_context *ctx, qos_canvas *c, const plutovg_path_t *path)
{
	State &state = state_of(c);
	plutovg_matrix_t inverse;
	if (!plutovg_matrix_invert(&state.matrix, &inverse)) {
		return;
	}
	plutovg_path_t *user = plutovg_path_clone(path);
	plutovg_path_transform(user, &inverse);
	plutovg_canvas_set_matrix(c->pvg, &state.matrix);
	plutovg_canvas_set_line_width(c->pvg, state.line_width);
	plutovg_canvas_set_line_cap(c->pvg, state.line_cap);
	plutovg_canvas_set_line_join(c->pvg, state.line_join);
	plutovg_canvas_set_miter_limit(c->pvg, state.miter_limit);
	plutovg_canvas_set_dash(c->pvg, state.dash_offset, state.dashes.empty() ? nullptr : state.dashes.data(),
		static_cast<int>(state.dashes.size()));
	apply_paint(ctx, c, false, &IDENTITY);
	plutovg_canvas_stroke_path(c->pvg, user);
	plutovg_path_destroy(user);
	drawn(c);
}

static duk_ret_t fill(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		fill_device_path(ctx, c, c->path, fill_rule_of(ctx, 0));
	}
	return 0;
}

static duk_ret_t stroke(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		stroke_device_path(ctx, c, c->path);
	}
	return 0;
}

static duk_ret_t clip(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	if (c != nullptr) {
		plutovg_canvas_set_matrix(c->pvg, &IDENTITY);
		plutovg_canvas_set_fill_rule(c->pvg, fill_rule_of(ctx, 0));
		plutovg_canvas_clip_path(c->pvg, c->path);
	}
	return 0;
}

/* A rectangle as a path in surface coordinates (a new path) */
static plutovg_path_t *device_rect(qos_canvas *c, float x, float y, float w, float h)
{
	plutovg_path_t *path = plutovg_path_create();
	plutovg_point_t corners[4] = {mapped(c, x, y), mapped(c, x + w, y), mapped(c, x + w, y + h), mapped(c, x, y + h)};
	plutovg_path_move_to(path, corners[0].x, corners[0].y);
	for (int i = 1; i < 4; i++) {
		plutovg_path_line_to(path, corners[i].x, corners[i].y);
	}
	plutovg_path_close(path);
	return path;
}

static duk_ret_t fill_rect(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c != nullptr && are_finite(ctx, 0, 4, v) && v[2] != 0 && v[3] != 0) {
		plutovg_path_t *path = device_rect(c, v[0], v[1], v[2], v[3]);
		fill_device_path(ctx, c, path, PLUTOVG_FILL_RULE_NON_ZERO);
		plutovg_path_destroy(path);
	}
	return 0;
}

static duk_ret_t stroke_rect(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c != nullptr && are_finite(ctx, 0, 4, v)) {
		plutovg_path_t *path = device_rect(c, v[0], v[1], v[2], v[3]);
		stroke_device_path(ctx, c, path);
		plutovg_path_destroy(path);
	}
	return 0;
}

/* clearRect: transparent black, in the clip, whatever the alpha and
 * compositing */
static duk_ret_t clear_rect(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	float v[4];
	if (c != nullptr && are_finite(ctx, 0, 4, v) && v[2] != 0 && v[3] != 0) {
		plutovg_path_t *path = device_rect(c, v[0], v[1], v[2], v[3]);
		plutovg_canvas_set_matrix(c->pvg, &IDENTITY);
		plutovg_canvas_set_fill_rule(c->pvg, PLUTOVG_FILL_RULE_NON_ZERO);
		plutovg_canvas_set_opacity(c->pvg, 1);
		plutovg_canvas_set_operator(c->pvg, PLUTOVG_OPERATOR_CLEAR);
		plutovg_canvas_set_rgba(c->pvg, 0, 0, 0, 0);
		plutovg_canvas_fill_path(c->pvg, path);
		plutovg_path_destroy(path);
		drawn(c);
	}
	return 0;
}

/* --- text --- */

struct TextPlace {
	float x;		/* the text's start */
	float y;		/* its baseline */
	float width;
	float ascent;
	float descent;		/* (positive) */
};

/* Where a text at (x, y) goes after textAlign and textBaseline */
static TextPlace place_text(const State &state, plutovg_font_face_t *face, const char *text, size_t length,
		float x, float y)
{
	TextPlace place = {x, y, 0, 0, 0};
	if (face == nullptr) {
		return place;
	}
	plutovg_rect_t extents;
	place.width = plutovg_font_face_text_extents(face, state.font_size, text, static_cast<int>(length),
		PLUTOVG_TEXT_ENCODING_UTF8, &extents);
	float ascent = 0, descent = 0, line_gap = 0;
	plutovg_font_face_get_metrics(face, state.font_size, &ascent, &descent, &line_gap, nullptr);
	place.ascent = ascent;
	place.descent = fabsf(descent);
	const std::string &align = state.text_align;
	if (align == "right" || align == "end") place.x = x - place.width;
	else if (align == "center") place.x = x - place.width / 2;
	const std::string &baseline = state.text_baseline;
	if (baseline == "top") place.y = y + place.ascent;
	else if (baseline == "hanging") place.y = y + place.ascent * 0.8f;
	else if (baseline == "middle") place.y = y + (place.ascent - place.descent) / 2;
	else if (baseline == "bottom" || baseline == "ideographic") place.y = y - place.descent;
	return place;
}

/* fillText/strokeText(text, x, y[, maxWidth]) */
static duk_ret_t draw_text(duk_context *ctx, bool is_fill)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	float v[2];
	if (c == nullptr || !are_finite(ctx, 1, 2, v)) {
		return 0;
	}
	State &state = state_of(c);
	plutovg_font_face_t *face = face_of(state);
	if (face == nullptr || length == 0) {
		return 0;
	}
	TextPlace place = place_text(state, face, text, length, v[0], v[1]);
	/* (narrowed to maxWidth about its start) */
	plutovg_matrix_t m = state.matrix;
	if (duk_get_top(ctx) > 3 && !duk_is_undefined(ctx, 3)) {
		double max_width = duk_to_number(ctx, 3);
		if (!isfinite(max_width) || max_width <= 0) {
			return 0;
		}
		if (place.width > max_width) {
			float factor = static_cast<float>(max_width) / place.width;
			float anchor = place.x;
			if (state.text_align == "right" || state.text_align == "end") {
				anchor = v[0];
			} else if (state.text_align == "center") {
				anchor = v[0];
			}
			m = compose(m, plutovg_matrix_t{factor, 0, 0, 1, anchor - anchor * factor, 0});
		}
	}
	plutovg_canvas_set_matrix(c->pvg, &m);
	plutovg_canvas_set_font(c->pvg, face, state.font_size);
	if (is_fill) {
		plutovg_canvas_set_fill_rule(c->pvg, PLUTOVG_FILL_RULE_NON_ZERO);
		apply_paint(ctx, c, true, &IDENTITY);
		plutovg_canvas_fill_text(c->pvg, text, static_cast<int>(length), PLUTOVG_TEXT_ENCODING_UTF8, place.x,
			place.y);
	} else {
		plutovg_canvas_set_line_width(c->pvg, state.line_width);
		plutovg_canvas_set_line_cap(c->pvg, state.line_cap);
		plutovg_canvas_set_line_join(c->pvg, state.line_join);
		plutovg_canvas_set_dash(c->pvg, state.dash_offset, state.dashes.empty() ? nullptr : state.dashes.data(),
			static_cast<int>(state.dashes.size()));
		apply_paint(ctx, c, false, &IDENTITY);
		plutovg_canvas_stroke_text(c->pvg, text, static_cast<int>(length), PLUTOVG_TEXT_ENCODING_UTF8,
			place.x, place.y);
	}
	drawn(c);
	return 0;
}

static duk_ret_t fill_text(duk_context *ctx) { return draw_text(ctx, true); }
static duk_ret_t stroke_text(duk_context *ctx) { return draw_text(ctx, false); }

/* measureText(text): a TextMetrics (its numbers relative to textAlign's
 * point and textBaseline's line) */
static duk_ret_t measure_text(duk_context *ctx)
{
	qos_canvas *c = drawing_of_this(ctx);
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	State state = c != nullptr ? state_of(c) : initial_state();
	plutovg_font_face_t *face = face_of(state);
	TextPlace place = place_text(state, face, text, length, 0, 0);
	plutovg_rect_t ink = {0, 0, 0, 0};
	if (face != nullptr && length > 0) {
		plutovg_font_face_text_extents(face, state.font_size, text, static_cast<int>(length),
			PLUTOVG_TEXT_ENCODING_UTF8, &ink);
	}
	duk_push_object(ctx);
	struct {
		const char *name;
		double value;
	} const fields[] = {
		{"width", place.width},
		{"actualBoundingBoxLeft", -(place.x + ink.x)},
		{"actualBoundingBoxRight", place.x + ink.x + ink.w},
		/* (the ink's y down from the baseline) */
		{"actualBoundingBoxAscent", -(ink.y) - place.y},
		{"actualBoundingBoxDescent", ink.y + ink.h + place.y},
		{"fontBoundingBoxAscent", place.ascent - place.y},
		{"fontBoundingBoxDescent", place.descent + place.y},
		{"emHeightAscent", place.ascent - place.y},
		{"emHeightDescent", place.descent + place.y},
		{"alphabeticBaseline", place.y},
	};
	for (const auto &field : fields) {
		duk_push_number(ctx, field.value);
		duk_put_prop_string(ctx, -2, field.name);
	}
	return 1;
}

/* --- images --- */

/* An image source's bitmap: a canvas's (flushed first) or a loaded img's;
 * NULL if there is nothing to draw */
static struct bitmap *bitmap_of_source(duk_context *ctx, duk_idx_t idx)
{
	dom_node *node = dukky_require_node(ctx, idx, false, "drawImage");
	dom_html_element_type type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	dom_node_type node_type = DOM_ELEMENT_NODE;
	if (dom_node_get_node_type(node, &node_type) == DOM_NO_ERR && node_type == DOM_ELEMENT_NODE) {
		dom_html_element_get_tag_type(reinterpret_cast<dom_html_element *>(node), &type);
	}
	bool is_canvas = type == DOM_HTML_ELEMENT_TYPE_CANVAS;
	bool is_img = type == DOM_HTML_ELEMENT_TYPE_IMG;
	if (is_canvas) {
		auto found = drawings().find(node);
		if (found != drawings().end()) {
			write_bitmap(found->second);
		}
		struct bitmap *bitmap = nullptr;
		dom_node_get_user_data(node, corestring_dom___ns_key_canvas_node_data, &bitmap);
		return bitmap;
	}
	if (is_img) {
		struct box *box = box_for_node(node);
		if (box == nullptr || box->object == nullptr) {
			return nullptr;
		}
		return content_get_bitmap(box->object);
	}
	return duk_error(ctx, DUK_ERR_TYPE_ERROR, "drawImage: not an image or canvas"), nullptr;
}

/* drawImage(image, dx, dy), (image, dx, dy, dw, dh), (image, sx, sy, sw,
 * sh, dx, dy, dw, dh) */
static duk_ret_t draw_image(duk_context *ctx)
{
	canvas_rendering_context2d_private_t *priv = private_of_this(ctx);
	struct bitmap *source = bitmap_of_source(ctx, 0);
	qos_canvas *c = drawing_of(priv);
	if (c == nullptr || source == nullptr) {
		return 0;
	}
	int source_width = guit->bitmap->get_width(source);
	int source_height = guit->bitmap->get_height(source);
	if (source_width <= 0 || source_height <= 0) {
		return 0;
	}
	float sx = 0, sy = 0, sw = static_cast<float>(source_width), sh = static_cast<float>(source_height);
	float dx, dy, dw = sw, dh = sh;
	duk_idx_t count = duk_get_top(ctx);
	float v[8];
	if (count >= 9) {
		if (!are_finite(ctx, 1, 8, v)) return 0;
		sx = v[0]; sy = v[1]; sw = v[2]; sh = v[3]; dx = v[4]; dy = v[5]; dw = v[6]; dh = v[7];
	} else if (count >= 5) {
		if (!are_finite(ctx, 1, 4, v)) return 0;
		dx = v[0]; dy = v[1]; dw = v[2]; dh = v[3];
	} else {
		if (!are_finite(ctx, 1, 2, v)) return 0;
		dx = v[0]; dy = v[1];
	}
	if (sw == 0 || sh == 0 || dw == 0 || dh == 0) {
		return 0;
	}
	/* the source's pixels, premultiplied (the same canvas: copied first,
	 * the surface may be the bitmap's newer) */
	plutovg_surface_t *texture = plutovg_surface_create(source_width, source_height);
	if (texture == nullptr) {
		return 0;
	}
	if (source == c->bitmap) {
		memcpy(plutovg_surface_get_data(texture), plutovg_surface_get_data(c->surface),
			static_cast<size_t>(plutovg_surface_get_stride(c->surface)) * c->height);
	} else {
		const unsigned char *pixels = guit->bitmap->get_buffer(source);
		size_t stride = guit->bitmap->get_rowstride(source);
		int texture_stride = plutovg_surface_get_stride(texture);
		for (int y = 0; y < source_height; y++) {
			plutovg_convert_rgba_to_argb(plutovg_surface_get_data(texture) + texture_stride * y,
				pixels + stride * y, source_width, 1, texture_stride);
		}
	}
	/* the texture placed: source (sx, sy, sw, sh) onto (dx, dy, dw, dh),
	 * then the matrix */
	plutovg_matrix_t placed = compose(state_of(c).matrix,
		plutovg_matrix_t{dw / sw, 0, 0, dh / sh, dx - sx * dw / sw, dy - sy * dh / sh});
	plutovg_path_t *path = device_rect(c, dx, dy, dw, dh);
	State &state = state_of(c);
	plutovg_canvas_set_matrix(c->pvg, &IDENTITY);
	plutovg_canvas_set_fill_rule(c->pvg, PLUTOVG_FILL_RULE_NON_ZERO);
	plutovg_canvas_set_opacity(c->pvg, 1);
	plutovg_canvas_set_operator(c->pvg, state.op);
	plutovg_canvas_set_texture(c->pvg, texture, PLUTOVG_TEXTURE_TYPE_PLAIN, state.alpha, &placed);
	plutovg_canvas_fill_path(c->pvg, path);
	plutovg_path_destroy(path);
	plutovg_surface_destroy(texture);
	drawn(c);
	return 0;
}

}

/* QOS: exported in dukky.h */
void dukky_canvas_flush(struct qos_canvas *c)
{
	if (c != nullptr) {
		canvas::write_bitmap(c);
	}
}

void dukky_canvas_bitmap_changed(struct qos_canvas *c)
{
	if (c != nullptr) {
		c->is_bitmap_newer = true;
	}
}

void dukky_canvas_free(struct qos_canvas *c)
{
	if (c == nullptr) {
		return;
	}
	if (c->is_flush_scheduled) {
		guit->misc->schedule(-1, canvas::scheduled_flush, c);
	}
	canvas::drawings().erase(reinterpret_cast<dom_node *>(c->priv->canvas));
	canvas::release_surface(c);
	delete c;
}

void dukky_canvas_install(duk_context *ctx)
{
	using namespace canvas;
	/* the context's prototype */
	duk_get_global_string(ctx, PROTO_MAGIC);
	duk_get_prop_string(ctx, -1, PROTO_NAME(CANVASRENDERINGCONTEXT2D));
	if (!duk_is_object(ctx, -1)) {
		duk_pop_2(ctx);
		return;
	}
	static const struct {
		const char *name;
		duk_c_function getter;
		duk_c_function setter;
	} attributes[] = {
		{"fillStyle", fill_style_get, fill_style_set},
		{"strokeStyle", stroke_style_get, stroke_style_set},
		{"globalAlpha", global_alpha_get, global_alpha_set},
		{"globalCompositeOperation", composite_get, composite_set},
		{"lineWidth", line_width_get, line_width_set},
		{"lineCap", line_cap_get, line_cap_set},
		{"lineJoin", line_join_get, line_join_set},
		{"miterLimit", miter_limit_get, miter_limit_set},
		{"lineDashOffset", dash_offset_get, dash_offset_set},
		{"font", font_get, font_set},
		{"textAlign", text_align_get, text_align_set},
		{"textBaseline", text_baseline_get, text_baseline_set},
	};
	for (const auto &attribute : attributes) {
		duk_push_string(ctx, attribute.name);
		duk_push_c_function(ctx, attribute.getter, 0);
		duk_push_c_function(ctx, attribute.setter, 1);
		duk_def_prop(ctx, -4, DUK_DEFPROP_HAVE_GETTER | DUK_DEFPROP_HAVE_SETTER | DUK_DEFPROP_HAVE_ENUMERABLE |
			DUK_DEFPROP_ENUMERABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	}
	static const struct {
		const char *name;
		duk_c_function method;
		duk_idx_t arguments;
	} methods[] = {
		{"save", save, 0}, {"restore", restore, 0},
		{"scale", scale, 2}, {"rotate", rotate, 1}, {"translate", translate, 2},
		{"transform", transform, 6}, {"setTransform", set_transform, DUK_VARARGS},
		{"resetTransform", reset_transform, 0},
		{"createLinearGradient", create_linear_gradient, 4},
		{"createRadialGradient", create_radial_gradient, 6},
		{"setLineDash", set_line_dash, 1}, {"getLineDash", get_line_dash, 0},
		{"beginPath", begin_path, 0}, {"closePath", close_path, 0},
		{"moveTo", move_to, 2}, {"lineTo", line_to, 2},
		{"quadraticCurveTo", quadratic_curve_to, 4}, {"bezierCurveTo", bezier_curve_to, 6},
		{"arc", arc, 6}, {"arcTo", arc_to, 5}, {"ellipse", ellipse, 8},
		{"rect", path_rect, 4}, {"roundRect", round_rect, 5},
		{"fill", fill, 1}, {"stroke", stroke, 0}, {"clip", clip, 1},
		{"fillRect", fill_rect, 4}, {"strokeRect", stroke_rect, 4}, {"clearRect", clear_rect, 4},
		{"fillText", fill_text, DUK_VARARGS}, {"strokeText", stroke_text, DUK_VARARGS},
		{"measureText", measure_text, 1},
		{"drawImage", draw_image, DUK_VARARGS},
	};
	for (const auto &method : methods) {
		duk_push_c_function(ctx, method.method, method.arguments);
		duk_put_prop_string(ctx, -2, method.name);
	}
	duk_pop_2(ctx);

	/* CanvasGradient: made by the context only */
	duk_push_c_function(ctx, [](duk_context *c) -> duk_ret_t {
		return duk_error(c, DUK_ERR_TYPE_ERROR, "Illegal constructor");
	}, 0);
	duk_push_object(ctx);
	duk_push_c_function(ctx, add_color_stop, 2);
	duk_put_prop_string(ctx, -2, "addColorStop");
	duk_dup(ctx, -2);
	duk_put_prop_string(ctx, -2, "constructor");
	duk_dup(ctx, -1);
	duk_put_global_string(ctx, GRADIENT_PROTOTYPE);
	duk_put_prop_string(ctx, -2, "prototype");
	duk_put_global_string(ctx, "CanvasGradient");
}
