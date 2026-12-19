// A Linux Wayland client for bin/linux: the build machine's libwayland-client
// (dynamic, its libraries in /data/linux) against QOS's Wayland server
// (data/bin/wayland, Docs/Wayland.md), as any Linux client reaches it: an
// AF_UNIX socket at $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY, the pool a memfd and
// the keymap a descriptor, both passed with SCM_RIGHTS. A window configured
// and acknowledged, a picture from the pool shown (released, frame done),
// the keymap mapped. Prints each check; the exit code is the number that
// failed. data/test/waytest runs it after its own checks.
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

static int failed;

static void check(const char *what, int ok)
{
	failed += ok ? 0 : 1;
	printf("linux_wayland: %s %s\n", what, ok ? "ok" : "FAILED");
	fflush(stdout);
}

struct client {
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	int has_xrgb;
	int32_t width, height;
	uint32_t configure_serial;
	int is_configured;
	int is_released;
	int is_frame_done;
	int has_keymap, is_keymap_readable;
};

static void shm_format(void *data, struct wl_shm *shm, uint32_t format)
{
	struct client *client = data;
	client->has_xrgb |= format == WL_SHM_FORMAT_XRGB8888;
}

static const struct wl_shm_listener shm_listener = {.format = shm_format};

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial)
{
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {.ping = wm_base_ping};

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	struct client *client = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		client->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
		wl_shm_add_listener(client->shm, &shm_listener, client);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		client->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(client->wm_base, &wm_base_listener, client);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		client->seat = wl_registry_bind(registry, name, &wl_seat_interface, 5);
	}
}

static void global_remove(void *data, struct wl_registry *registry, uint32_t name) {}

static const struct wl_registry_listener registry_listener = {.global = global, .global_remove = global_remove};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel, int32_t width, int32_t height, struct wl_array *states)
{
	struct client *client = data;
	client->width = width;
	client->height = height;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {}

static const struct xdg_toplevel_listener toplevel_listener = {.configure = toplevel_configure, .close = toplevel_close};

static void surface_configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
	struct client *client = data;
	client->configure_serial = serial;
	client->is_configured = 1;
}

static const struct xdg_surface_listener surface_listener = {.configure = surface_configure};

static void buffer_release(void *data, struct wl_buffer *buffer)
{
	struct client *client = data;
	client->is_released = 1;
}

static const struct wl_buffer_listener buffer_listener = {.release = buffer_release};

static void frame_done(void *data, struct wl_callback *callback, uint32_t time)
{
	struct client *client = data;
	client->is_frame_done = 1;
}

static const struct wl_callback_listener frame_listener = {.done = frame_done};

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format, int fd, uint32_t size)
{
	struct client *client = data;
	client->has_keymap = 1;
	const char start[] = "xkb_keymap";
	if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > sizeof(start)) {
		void *text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (text != MAP_FAILED) {
			client->is_keymap_readable = memcmp(text, start, sizeof(start) - 1) == 0;
			munmap(text, size);
		}
	}
	close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {}
static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial, struct wl_surface *surface) {}
static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {}
static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial, uint32_t depressed, uint32_t latched,
	uint32_t locked, uint32_t group) {}
static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard, int32_t rate, int32_t delay) {}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat_info,
};

// Rings of colour around the middle
static void draw(uint32_t *pixels, int32_t width, int32_t height)
{
	for (int32_t y = 0; y < height; ++y) {
		for (int32_t x = 0; x < width; ++x) {
			const int32_t dx = x - width / 2, dy = y - height / 2;
			const uint32_t ring = (uint32_t)(dx * dx + dy * dy) / 2048;
			pixels[(size_t)y * width + x] = (ring * 37 % 256) << 16 | (ring * 91 % 256) << 8 | (ring * 13 % 256);
		}
	}
}

int main(void)
{
	// as QOS's server is reached (Src/user/wayland/connections.h)
	setenv("XDG_RUNTIME_DIR", "/run", 0);
	setenv("WAYLAND_DISPLAY", "wayland-0", 0);
	struct wl_display *display = wl_display_connect(NULL);
	check("connected", display != NULL);
	if (display == NULL) {
		return failed;
	}
	struct client client = {0};
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, &client);
	wl_display_roundtrip(display);
	wl_display_roundtrip(display);	// wl_shm's formats
	check("the globals", client.compositor && client.shm && client.wm_base && client.seat && client.has_xrgb);
	if (!client.compositor || !client.shm || !client.wm_base || !client.seat) {
		wl_display_disconnect(display);
		return failed;
	}

	struct wl_surface *surface = wl_compositor_create_surface(client.compositor);
	struct xdg_surface *xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, surface);
	xdg_surface_add_listener(xdg_surface, &surface_listener, &client);
	struct xdg_toplevel *toplevel = xdg_surface_get_toplevel(xdg_surface);
	xdg_toplevel_add_listener(toplevel, &toplevel_listener, &client);
	xdg_toplevel_set_title(toplevel, "linux_wayland");
	wl_surface_commit(surface);
	while (!client.is_configured && wl_display_dispatch(display) != -1) {
	}
	check("a window configured", client.is_configured && client.width > 0 && client.height > 0);
	if (!client.is_configured || client.width <= 0 || client.height <= 0) {
		wl_display_disconnect(display);
		return failed;
	}
	xdg_surface_ack_configure(xdg_surface, client.configure_serial);

	const int32_t stride = client.width * 4;
	const size_t size = (size_t)stride * client.height;
	const int fd = memfd_create("linux_wayland", MFD_CLOEXEC);
	uint32_t *pixels = MAP_FAILED;
	if (fd >= 0 && ftruncate(fd, (off_t)size) == 0) {
		pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	}
	check("a memfd mapped shared", pixels != MAP_FAILED);
	if (pixels != MAP_FAILED) {
		draw(pixels, client.width, client.height);
		struct wl_shm_pool *pool = wl_shm_create_pool(client.shm, fd, (int32_t)size);
		struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, client.width, client.height, stride, WL_SHM_FORMAT_XRGB8888);
		wl_buffer_add_listener(buffer, &buffer_listener, &client);
		wl_shm_pool_destroy(pool);
		wl_surface_attach(surface, buffer, 0, 0);
		wl_surface_damage(surface, 0, 0, client.width, client.height);
		struct wl_callback *frame = wl_surface_frame(surface);
		wl_callback_add_listener(frame, &frame_listener, &client);
		wl_surface_commit(surface);
		while (!(client.is_released && client.is_frame_done) && wl_display_dispatch(display) != -1) {
		}
		check("a picture from the pool: released, frame done", client.is_released && client.is_frame_done);
		printf("linux_wayland: showing the picture\n");
		fflush(stdout);
		sleep(1);
	}

	struct wl_keyboard *keyboard = wl_seat_get_keyboard(client.seat);
	wl_keyboard_add_listener(keyboard, &keyboard_listener, &client);
	wl_display_roundtrip(display);
	check("the keymap, mapped from its descriptor", client.has_keymap && client.is_keymap_readable);

	const int error = wl_display_get_error(display);
	check("no protocol error", error == 0);
	wl_display_disconnect(display);
	printf("linux_wayland: %d failed\n", failed);
	return failed;
}
