/* libnsfb's surface "qos": NetSurf's framebuffer on QOS. The picture is
 * drawn in memory of the program's own and goes to the module display
 * (qos_screen.cpp) at every update, the changed rows whole; keys come from
 * the keyboard topic as USB HID usages and are turned into libnsfb's codes;
 * the numeric keypad is the pointer (mouse keys, below). Copied into libnsfb's src/surface by ports/netsurf.sh. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "libnsfb.h"
#include "libnsfb_plot.h"
#include "libnsfb_event.h"
#include "libnsfb_plot_util.h"

#include "nsfb.h"
#include "surface.h"
#include "plot.h"
#include "cursor.h"

#include "qos_screen.h"

static int qos_defaults(nsfb_t *nsfb)
{
	if (!qos_screen_size(&nsfb->width, &nsfb->height)) {
		return -1;
	}
	nsfb->format = NSFB_FMT_XRGB8888;
	select_plotters(nsfb);
	return 0;
}

static int qos_initialise(nsfb_t *nsfb)
{
	const size_t size = (size_t)nsfb->width * nsfb->height * 4;
	uint8_t *pixels = realloc(nsfb->ptr, size);
	if (pixels == NULL) {
		return -1;
	}
	memset(pixels, 0, size);
	nsfb->ptr = pixels;
	nsfb->linelen = nsfb->width * 4;
	return 0;
}

/* The screen's size only, and the format the display takes */
static int qos_geometry(nsfb_t *nsfb, int width, int height, enum nsfb_format_e format)
{
	(void)nsfb;
	(void)width;
	(void)height;
	if (format != NSFB_FMT_ANY && format != NSFB_FMT_XRGB8888) {
		return -1;
	}
	return 0;
}

static int qos_finalise(nsfb_t *nsfb)
{
	free(nsfb->ptr);
	nsfb->ptr = NULL;
	return 0;
}

/* The rows of box onto the screen */
static int put_rows(nsfb_t *nsfb, const nsfb_bbox_t *box)
{
	int top = box->y0 < 0 ? 0 : box->y0;
	int bottom = box->y1 > nsfb->height ? nsfb->height : box->y1;
	if (bottom <= top) {
		return 0;
	}
	const size_t offset = (size_t)top * nsfb->linelen;
	return qos_screen_put(offset, nsfb->ptr + offset, (size_t)(bottom - top) * nsfb->linelen) ? 0 : -1;
}

/* The pointer is drawn into the picture itself: taken out before what is
 * drawn under it, put back at the update (as libnsfb's SDL surface does) */
static int qos_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	struct nsfb_cursor_s *cursor = nsfb->cursor;
	if (cursor != NULL && cursor->plotted && nsfb_plot_bbox_intersect(box, &cursor->loc)) {
		nsfb_cursor_clear(nsfb, cursor);
	}
	return 0;
}

static int qos_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	struct nsfb_cursor_s *cursor = nsfb->cursor;
	if (cursor != NULL && !cursor->plotted) {
		nsfb_cursor_plot(nsfb, cursor);
	}
	return put_rows(nsfb, box);
}

/* The pointer moved: where it was and where it is now */
static int qos_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
	nsfb_bbox_t moved;
	nsfb_bbox_t now;
	if (cursor == NULL || !cursor->plotted) {
		return true;
	}
	now = cursor->loc;
	now.x0 -= cursor->hotspot_x;
	now.y0 -= cursor->hotspot_y;
	now.x1 -= cursor->hotspot_x;
	now.y1 -= cursor->hotspot_y;
	nsfb_plot_add_rect(&cursor->savloc, &now, &moved);
	nsfb_cursor_clear(nsfb, cursor);
	nsfb_cursor_plot(nsfb, cursor);
	put_rows(nsfb, &moved);
	return true;
}

/* USB HID usages (keyboard page) to libnsfb's codes */
static enum nsfb_key_code_e code_of(uint32_t key)
{
	static const char ROW[] = "\r\x1b\b\t -=[]\\#;'`,./";	/* 0x28 .. 0x38 */
	if (key >= 0x04 && key <= 0x1D) {
		return (enum nsfb_key_code_e)('a' + (key - 0x04));
	}
	if (key >= 0x1E && key <= 0x26) {
		return (enum nsfb_key_code_e)('1' + (key - 0x1E));
	}
	if (key == 0x27) {
		return NSFB_KEY_0;
	}
	if (key >= 0x28 && key <= 0x38) {
		return (enum nsfb_key_code_e)(unsigned char)ROW[key - 0x28];
	}
	if (key >= 0x3A && key <= 0x45) {
		return (enum nsfb_key_code_e)(NSFB_KEY_F1 + (key - 0x3A));
	}
	if (key >= 0x59 && key <= 0x61) {
		return (enum nsfb_key_code_e)(NSFB_KEY_KP1 + (key - 0x59));
	}
	switch (key) {
	case 0x39: return NSFB_KEY_CAPSLOCK;
	case 0x46: return NSFB_KEY_PRINT;
	case 0x47: return NSFB_KEY_SCROLLOCK;
	case 0x48: return NSFB_KEY_PAUSE;
	case 0x49: return NSFB_KEY_INSERT;
	case 0x4A: return NSFB_KEY_HOME;
	case 0x4B: return NSFB_KEY_PAGEUP;
	case 0x4C: return NSFB_KEY_DELETE;
	case 0x4D: return NSFB_KEY_END;
	case 0x4E: return NSFB_KEY_PAGEDOWN;
	case 0x4F: return NSFB_KEY_RIGHT;
	case 0x50: return NSFB_KEY_LEFT;
	case 0x51: return NSFB_KEY_DOWN;
	case 0x52: return NSFB_KEY_UP;
	case 0x53: return NSFB_KEY_NUMLOCK;
	case 0x54: return NSFB_KEY_KP_DIVIDE;
	case 0x55: return NSFB_KEY_KP_MULTIPLY;
	case 0x56: return NSFB_KEY_KP_MINUS;
	case 0x57: return NSFB_KEY_KP_PLUS;
	case 0x58: return NSFB_KEY_KP_ENTER;
	case 0x62: return NSFB_KEY_KP0;
	case 0x63: return NSFB_KEY_KP_PERIOD;
	case 0x65: return NSFB_KEY_MENU;
	case 0xE0: return NSFB_KEY_LCTRL;
	case 0xE1: return NSFB_KEY_LSHIFT;
	case 0xE2: return NSFB_KEY_LALT;
	case 0xE3: return NSFB_KEY_LSUPER;
	case 0xE4: return NSFB_KEY_RCTRL;
	case 0xE5: return NSFB_KEY_RSHIFT;
	case 0xE6: return NSFB_KEY_RALT;
	case 0xE7: return NSFB_KEY_RSUPER;
	default: return NSFB_KEY_UNKNOWN;
	}
}

/* Mouse keys: QOS has no pointer, so the numeric keypad is one. Its digits
 * around 5 move it (held, further each time), 5 and Enter are the left
 * button, 0 the right one. */
enum { KEYPAD_1 = 0x59, KEYPAD_5 = 0x5D, KEYPAD_9 = 0x61, KEYPAD_0 = 0x62, KEYPAD_ENTER = 0x58 };
enum { STEP = 8, FASTEST = 48 };

static int held_steps;	/* how often the moving key came again while held */

/* Whether key is one of the mouse keys; then its event in event, or none (false in *is_event) */
static bool mouse_key(uint32_t key, int is_down, nsfb_event_t *event, bool *is_event)
{
	*is_event = false;
	if (key >= KEYPAD_1 && key <= KEYPAD_9 && key != KEYPAD_5) {
		/* from keypad 1 (down and left) to keypad 9 (up and right) */
		static const int DX[] = {-1, 0, 1, -1, 0, 1, -1, 0, 1};
		static const int DY[] = {1, 1, 1, 0, 0, 0, -1, -1, -1};
		const int at = (int)(key - KEYPAD_1);
		int step = 0;
		if (is_down == 0) {
			held_steps = 0;
			return true;
		}
		held_steps = is_down == 2 ? held_steps + 1 : 0;
		step = STEP + held_steps * 2;
		if (step > FASTEST) {
			step = FASTEST;
		}
		event->type = NSFB_EVENT_MOVE_RELATIVE;
		event->value.vector.x = DX[at] * step;
		event->value.vector.y = DY[at] * step;
		event->value.vector.z = 0;
		*is_event = true;
		return true;
	}
	if (key == KEYPAD_5 || key == KEYPAD_ENTER || key == KEYPAD_0) {
		if (is_down == 2) {
			return true;
		}
		event->type = is_down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
		event->value.keycode = key == KEYPAD_0 ? NSFB_KEY_MOUSE_3 : NSFB_KEY_MOUSE_1;
		*is_event = true;
		return true;
	}
	return false;
}

static bool qos_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
	int is_down = 0;
	uint32_t key = 0;
	bool is_event = false;
	(void)nsfb;
	if (!qos_screen_key(timeout, &is_down, &key)) {
		event->type = NSFB_EVENT_CONTROL;
		event->value.controlcode = NSFB_CONTROL_TIMEOUT;
		return true;
	}
	if (mouse_key(key, is_down, event, &is_event)) {
		if (!is_event) {
			event->type = NSFB_EVENT_CONTROL;
			event->value.controlcode = NSFB_CONTROL_NONE;
		}
		return true;
	}
	event->type = is_down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
	event->value.keycode = code_of(key);
	return true;
}

const nsfb_surface_rtns_t qos_rtns = {
	.defaults = qos_defaults,
	.initialise = qos_initialise,
	.finalise = qos_finalise,
	.geometry = qos_geometry,
	.input = qos_input,
	.claim = qos_claim,
	.update = qos_update,
	.cursor = qos_cursor,
};

NSFB_SURFACE_DEF(qos, NSFB_SURFACE_LINUX, &qos_rtns)
