// The Wayland server's core (Src/user/wayland/server) against real clients:
// the build machine's libwayland-client (xdg-shell's client code from its
// wayland-scanner) on socketpairs, the server's Client and Server on the
// other ends, a screen in memory. Windows configured, placed side by side,
// their pixels on the screen, buffers released, frame callbacks, keys to the
// focused window, a client's mistake. Not among the default tests: it needs
// libwayland-dev (tools/tests/run.sh wayland_server).
#include "client.h"
#include "seams.h"
#include "keys.h"
#include "server.h"

#include "xdg-shell-client-protocol.h"

#include <wayland-client.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

namespace wayland_server_test::detail {

namespace server = wayland::server;
namespace wire = wayland::wire;

int checks = 0;
int failures = 0;

void check(const char *name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name);
	}
}

constexpr server::Size SCREEN{320, 200};
constexpr server::Pixel BACKGROUND = 0x00203040;

class MemoryScreen final : public server::Screen {
public:
	std::vector<server::Pixel> pixels = std::vector<server::Pixel>(SCREEN.width * SCREEN.height, 0);
	int presented = 0;

	server::Size size() const override { return SCREEN; }
	std::uint32_t refresh_millihertz() const override { return 50000; }
	void put_row(const std::uint32_t x, const std::uint32_t y, const std::span<const server::Pixel> row) override
	{
		check("screen: a row within", x + row.size() <= SCREEN.width && y < SCREEN.height);
		std::copy(row.begin(), row.end(), pixels.begin() + y * SCREEN.width + x);
	}
	void present() override { ++presented; }
	server::Pixel at(const std::uint32_t x, const std::uint32_t y) const { return pixels[y * SCREEN.width + x]; }
};

// A pool: the client's file, read where it is
class FilePool final : public server::PoolMemory {
public:
	explicit FilePool(const int descriptor) : descriptor_{descriptor} {}
	~FilePool() override { close(descriptor_); }
	bool read(const std::uint64_t offset, const std::span<std::byte> into) override
	{
		return pread(descriptor_, into.data(), into.size(), static_cast<off_t>(offset)) == static_cast<ssize_t>(into.size());
	}
	bool grow(std::uint32_t) override { return true; }

private:
	int descriptor_;
};

class FileHandles final : public server::Handles {
public:
	std::unique_ptr<server::PoolMemory> open_pool(const wire::Handle handle, std::uint32_t) override
	{
		return std::make_unique<FilePool>(static_cast<int>(handle));
	}
	std::optional<wire::Handle> share(const std::span<const std::byte> bytes) override
	{
		const int descriptor = memfd_create("keymap", MFD_CLOEXEC);
		if (descriptor < 0 || write(descriptor, bytes.data(), bytes.size()) != static_cast<ssize_t>(bytes.size())) {
			return std::nullopt;
		}
		shared.push_back(descriptor);
		return wire::Handle{static_cast<std::uint32_t>(descriptor)};
	}
	void drop(const wire::Handle handle) override { close(static_cast<int>(handle)); }
	~FileHandles() override
	{
		for (const int descriptor : shared) {
			close(descriptor);
		}
	}

private:
	std::vector<int> shared;
};

// The server's side of one connection
struct Connection {
	int socket;
	FileHandles handles;
	std::unique_ptr<server::Client> client;
	bool is_closed = false;

	// What the client sent, into the server; what the server has, out
	void pump()
	{
		if (is_closed) {
			return;
		}
		std::vector<std::byte> bytes;
		std::vector<wire::Handle> descriptors;
		while (true) {
			std::array<std::byte, 4096> buffer;
			alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * 28)> control;
			iovec part{buffer.data(), buffer.size()};
			msghdr message{};
			message.msg_iov = &part;
			message.msg_iovlen = 1;
			message.msg_control = control.data();
			message.msg_controllen = control.size();
			const auto got = recvmsg(socket, &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
			if (got <= 0) {
				break;
			}
			bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + got);
			for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
				const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
				for (std::size_t i = 0; i < count; ++i) {
					int descriptor;
					std::memcpy(&descriptor, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
					descriptors.push_back(wire::Handle{static_cast<std::uint32_t>(descriptor)});
				}
			}
		}
		const bool is_fine = client->receive(bytes, descriptors);
		send();
		if (!is_fine) {
			is_closed = true;
			client.reset();
			close(socket);
		}
	}

	void send()
	{
		if (is_closed) {
			return;
		}
		auto &out = client->output();
		if (out.bytes.empty()) {
			return;
		}
		iovec part{out.bytes.data(), out.bytes.size()};
		msghdr message{};
		message.msg_iov = &part;
		message.msg_iovlen = 1;
		alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * 28)> control{};
		if (!out.handles.empty()) {
			message.msg_control = control.data();
			message.msg_controllen = CMSG_SPACE(sizeof(int) * out.handles.size());
			auto *header = CMSG_FIRSTHDR(&message);
			header->cmsg_level = SOL_SOCKET;
			header->cmsg_type = SCM_RIGHTS;
			header->cmsg_len = CMSG_LEN(sizeof(int) * out.handles.size());
			for (std::size_t i = 0; i < out.handles.size(); ++i) {
				const int descriptor = static_cast<int>(out.handles[i]);
				std::memcpy(CMSG_DATA(header) + i * sizeof(int), &descriptor, sizeof(int));
			}
		}
		check("server: sent whole", sendmsg(socket, &message, 0) == static_cast<ssize_t>(out.bytes.size()));
		out.bytes.clear();
		out.handles.clear();
	}
};

// One client program: its objects and what it heard
struct TestClient {
	wl_display *display = nullptr;
	wl_registry *registry = nullptr;
	wl_compositor *compositor = nullptr;
	wl_shm *shm = nullptr;
	xdg_wm_base *wm_base = nullptr;
	wl_output *output = nullptr;
	wl_seat *seat = nullptr;
	wl_keyboard *keyboard = nullptr;
	wl_surface *surface = nullptr;
	xdg_surface *window_surface = nullptr;
	xdg_toplevel *toplevel = nullptr;
	wl_buffer *buffer = nullptr;
	int pool_file = -1;

	std::vector<std::string> globals;
	std::int32_t configured_width = -1;
	std::int32_t configured_height = -1;
	bool is_activated = false;
	std::uint32_t configure_serial = 0;
	int configures = 0;
	std::int32_t mode_width = 0;
	std::int32_t mode_refresh = 0;
	bool is_output_done = false;
	std::uint32_t capabilities = 0;
	bool is_released = false;
	std::uint32_t frame_time = 0;
	bool is_frame_done = false;
	bool has_keyboard_focus = false;
	std::vector<std::uint32_t> keys;
	std::uint32_t locked = 0;	// wl_keyboard.modifiers' last
	std::uint32_t keymap_size = 0;
};

void add_listeners(TestClient &client);

void on_global(void *data, wl_registry *registry, const std::uint32_t name, const char *interface, const std::uint32_t version)
{
	auto &client = *static_cast<TestClient *>(data);
	client.globals.push_back(std::string{interface} + " " + std::to_string(version));
	const std::string_view kind{interface};
	if (kind == "wl_compositor") {
		client.compositor = static_cast<wl_compositor *>(wl_registry_bind(registry, name, &wl_compositor_interface, 4));
	} else if (kind == "wl_shm") {
		client.shm = static_cast<wl_shm *>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
	} else if (kind == "xdg_wm_base") {
		client.wm_base = static_cast<xdg_wm_base *>(wl_registry_bind(registry, name, &xdg_wm_base_interface, 5));
	} else if (kind == "wl_output") {
		client.output = static_cast<wl_output *>(wl_registry_bind(registry, name, &wl_output_interface, 4));
	} else if (kind == "wl_seat") {
		client.seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, 7));
	}
	add_listeners(client);
}
void on_global_remove(void *, wl_registry *, std::uint32_t) {}
constexpr wl_registry_listener REGISTRY{on_global, on_global_remove};

void on_geometry(void *, wl_output *, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char *, const char *, std::int32_t) {}
void on_mode(void *data, wl_output *, std::uint32_t, const std::int32_t width, std::int32_t, const std::int32_t refresh)
{
	static_cast<TestClient *>(data)->mode_width = width;
	static_cast<TestClient *>(data)->mode_refresh = refresh;
}
void on_output_done(void *data, wl_output *) { static_cast<TestClient *>(data)->is_output_done = true; }
void on_scale(void *, wl_output *, std::int32_t) {}
void on_name(void *, wl_output *, const char *) {}
void on_description(void *, wl_output *, const char *) {}
constexpr wl_output_listener OUTPUT{on_geometry, on_mode, on_output_done, on_scale, on_name, on_description};

void on_capabilities(void *data, wl_seat *, const std::uint32_t capabilities) { static_cast<TestClient *>(data)->capabilities = capabilities; }
void on_seat_name(void *, wl_seat *, const char *) {}
constexpr wl_seat_listener SEAT{on_capabilities, on_seat_name};

void on_keymap(void *data, wl_keyboard *, std::uint32_t, const std::int32_t descriptor, const std::uint32_t size)
{
	static_cast<TestClient *>(data)->keymap_size = size;
	close(descriptor);
}
void on_enter(void *data, wl_keyboard *, std::uint32_t, wl_surface *, wl_array *) { static_cast<TestClient *>(data)->has_keyboard_focus = true; }
void on_leave(void *data, wl_keyboard *, std::uint32_t, wl_surface *) { static_cast<TestClient *>(data)->has_keyboard_focus = false; }
void on_key(void *data, wl_keyboard *, std::uint32_t, std::uint32_t, const std::uint32_t key, const std::uint32_t state)
{
	static_cast<TestClient *>(data)->keys.push_back(key * 2 + state);
}
void on_modifiers(void *data, wl_keyboard *, std::uint32_t, std::uint32_t, std::uint32_t, const std::uint32_t locked, std::uint32_t)
{
	static_cast<TestClient *>(data)->locked = locked;
}
void on_repeat_info(void *, wl_keyboard *, std::int32_t, std::int32_t) {}
constexpr wl_keyboard_listener KEYBOARD{on_keymap, on_enter, on_leave, on_key, on_modifiers, on_repeat_info};

void on_ping(void *, xdg_wm_base *wm_base, const std::uint32_t serial) { xdg_wm_base_pong(wm_base, serial); }
constexpr xdg_wm_base_listener WM_BASE{on_ping};

void on_surface_configure(void *data, xdg_surface *, const std::uint32_t serial)
{
	auto &client = *static_cast<TestClient *>(data);
	client.configure_serial = serial;
	++client.configures;
}
constexpr xdg_surface_listener XDG_SURFACE{on_surface_configure};

void on_toplevel_configure(void *data, xdg_toplevel *, const std::int32_t width, const std::int32_t height, wl_array *states)
{
	auto &client = *static_cast<TestClient *>(data);
	client.configured_width = width;
	client.configured_height = height;
	client.is_activated = false;
	for (std::size_t i = 0; i < states->size / sizeof(std::uint32_t); ++i) {
		client.is_activated = client.is_activated || static_cast<const std::uint32_t *>(states->data)[i] == XDG_TOPLEVEL_STATE_ACTIVATED;
	}
}
void on_close(void *, xdg_toplevel *) {}
void on_bounds(void *, xdg_toplevel *, std::int32_t, std::int32_t) {}
void on_wm_capabilities(void *, xdg_toplevel *, wl_array *) {}
constexpr xdg_toplevel_listener TOPLEVEL{on_toplevel_configure, on_close, on_bounds, on_wm_capabilities};

void on_release(void *data, wl_buffer *) { static_cast<TestClient *>(data)->is_released = true; }
constexpr wl_buffer_listener BUFFER{on_release};

void on_frame_done(void *data, wl_callback *callback, const std::uint32_t time)
{
	auto &client = *static_cast<TestClient *>(data);
	client.is_frame_done = true;
	client.frame_time = time;
	wl_callback_destroy(callback);
}
constexpr wl_callback_listener FRAME{on_frame_done};

// Each as soon as it is bound, before its first events come
void add_listeners(TestClient &client)
{
	if (client.output != nullptr && wl_proxy_get_listener(reinterpret_cast<wl_proxy *>(client.output)) == nullptr) {
		wl_output_add_listener(client.output, &OUTPUT, &client);
	}
	if (client.seat != nullptr && wl_proxy_get_listener(reinterpret_cast<wl_proxy *>(client.seat)) == nullptr) {
		wl_seat_add_listener(client.seat, &SEAT, &client);
	}
	if (client.wm_base != nullptr && wl_proxy_get_listener(reinterpret_cast<wl_proxy *>(client.wm_base)) == nullptr) {
		xdg_wm_base_add_listener(client.wm_base, &WM_BASE, &client);
	}
}

// The client reads and handles what the server sent so far, without waiting
void client_takes_in(TestClient &client)
{
	wl_display_flush(client.display);
	while (wl_display_prepare_read(client.display) != 0) {
		wl_display_dispatch_pending(client.display);
	}
	pollfd waiting{wl_display_get_fd(client.display), POLLIN, 0};
	if (poll(&waiting, 1, 0) > 0) {
		wl_display_read_events(client.display);
	} else {
		wl_display_cancel_read(client.display);
	}
	wl_display_dispatch_pending(client.display);
	wl_display_flush(client.display);
}

// Back and forth until neither side has anything left
void exchange(std::vector<std::pair<TestClient *, Connection *>> pairs)
{
	for (int round = 0; round < 8; ++round) {
		for (auto &[client, connection] : pairs) {
			wl_display_flush(client->display);
			connection->pump();
			client_takes_in(*client);
		}
	}
}

std::unique_ptr<Connection> connect(server::Server &the_server, TestClient &client)
{
	int sockets[2];
	check("socketpair", socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	auto connection = std::make_unique<Connection>();
	connection->socket = sockets[1];
	connection->client = std::make_unique<server::Client>(the_server, connection->handles);
	client.display = wl_display_connect_to_fd(sockets[0]);
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &REGISTRY, &client);
	return connection;
}

server::Pixel pattern(const std::uint32_t x, const std::uint32_t y)
{
	return 0xFF000000 | (x & 0xFF) << 8 | (y & 0xFF);
}

// A window with a buffer of width by height, drawn with pattern
void open_window(TestClient &client, Connection &connection)
{
	exchange({{&client, &connection}});	// the globals, bound
	client.keyboard = wl_seat_get_keyboard(client.seat);
	wl_keyboard_add_listener(client.keyboard, &KEYBOARD, &client);
	client.surface = wl_compositor_create_surface(client.compositor);
	client.window_surface = xdg_wm_base_get_xdg_surface(client.wm_base, client.surface);
	xdg_surface_add_listener(client.window_surface, &XDG_SURFACE, &client);
	client.toplevel = xdg_surface_get_toplevel(client.window_surface);
	xdg_toplevel_add_listener(client.toplevel, &TOPLEVEL, &client);
	xdg_toplevel_set_title(client.toplevel, "test");
	wl_surface_commit(client.surface);
	exchange({{&client, &connection}});
}

void draw(TestClient &client, Connection &connection, const std::uint32_t width, const std::uint32_t height)
{
	const auto stride = width * 4;
	const auto size = stride * height;
	client.pool_file = memfd_create("pool", MFD_CLOEXEC);
	check("draw: pool file", ftruncate(client.pool_file, size) == 0);
	auto *const pixels = static_cast<std::uint32_t *>(mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, client.pool_file, 0));
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			pixels[y * width + x] = pattern(x, y);
		}
	}
	munmap(pixels, size);
	auto *const pool = wl_shm_create_pool(client.shm, client.pool_file, static_cast<std::int32_t>(size));
	client.buffer = wl_shm_pool_create_buffer(pool, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
		static_cast<std::int32_t>(stride), WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(client.buffer, &BUFFER, &client);
	wl_shm_pool_destroy(pool);
	xdg_surface_ack_configure(client.window_surface, client.configure_serial);
	wl_surface_attach(client.surface, client.buffer, 0, 0);
	wl_surface_damage_buffer(client.surface, 0, 0, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height));
	auto *const frame = wl_surface_frame(client.surface);
	wl_callback_add_listener(frame, &FRAME, &client);
	wl_surface_commit(client.surface);
	exchange({{&client, &connection}});
}

template <typename Proxy>
void destroy(Proxy *const proxy)
{
	if (proxy != nullptr) {
		wl_proxy_destroy(reinterpret_cast<wl_proxy *>(proxy));
	}
}

void close_client(TestClient &client)
{
	if (client.pool_file >= 0) {
		close(client.pool_file);
	}
	destroy(client.buffer);
	destroy(client.toplevel);
	destroy(client.window_surface);
	destroy(client.surface);
	destroy(client.keyboard);
	destroy(client.seat);
	destroy(client.output);
	destroy(client.wm_base);
	destroy(client.shm);
	destroy(client.compositor);
	destroy(client.registry);
	wl_display_disconnect(client.display);
}

bool shows_pattern(const MemoryScreen &screen, const std::uint32_t left, const std::uint32_t width, const std::uint32_t height)
{
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			if (screen.at(left + x, y) != (pattern(x, y) & 0x00FFFFFF)) {
				return false;
			}
		}
	}
	return true;
}

void test_one_window()
{
	MemoryScreen screen;
	server::Server the_server{screen};
	const std::string keymap{"xkb_keymap {};"};
	the_server.set_keymap(std::as_bytes(std::span{keymap.c_str(), keymap.size() + 1}));
	TestClient client;
	auto connection = connect(the_server, client);
	open_window(client, *connection);

	check("one: the globals", client.globals == std::vector<std::string>{"wl_compositor 6", "wl_shm 1", "xdg_wm_base 5", "wl_output 4", "wl_seat 7"});
	check("one: the output's mode", client.mode_width == 320 && client.mode_refresh == 50000 && client.is_output_done);
	check("one: a keyboard", client.capabilities == WL_SEAT_CAPABILITY_KEYBOARD && client.keymap_size == keymap.size() + 1);
	check("one: configured to the whole screen", client.configured_width == 320 && client.configured_height == 200
		&& client.configures == 1 && client.is_activated);
	check("one: keyboard focus", client.has_keyboard_focus);

	draw(client, *connection, 100, 50);
	check("one: released at once", client.is_released);
	check("one: no frame before a picture", !client.is_frame_done);
	the_server.compose(1234);
	connection->send();
	client_takes_in(client);
	check("one: presented", screen.presented == 1);
	check("one: the pixels", shows_pattern(screen, 0, 100, 50));
	check("one: background beside", screen.at(100, 0) == BACKGROUND && screen.at(319, 199) == BACKGROUND && screen.at(0, 50) == BACKGROUND);
	check("one: frame done with the time", client.is_frame_done && client.frame_time == 1234);

	the_server.key({.code = 30, .is_pressed = true, .modifiers = 0, .locks = 0, .milliseconds = 5});
	the_server.key({.code = 30, .is_pressed = true, .modifiers = 0, .locks = 0, .milliseconds = 6});	// QOS's repeat
	the_server.key({.code = 30, .is_pressed = false, .modifiers = 0, .locks = 0, .milliseconds = 7});
	connection->send();
	client_takes_in(client);
	check("one: the key, pressed once and released", client.keys == std::vector<std::uint32_t>{61, 60});
	check("one: no lock", client.locked == 0);
	the_server.key({.code = 69, .is_pressed = true, .modifiers = 0, .locks = server::keys::xkb_locks(true), .milliseconds = 8});
	connection->send();
	client_takes_in(client);
	check("one: Num Lock is Mod2", client.locked == 1u << 4);

	close_client(client);
	connection->pump();
	check("one: gone after the connection closed", !connection->is_closed || connection->client == nullptr);
}

void test_two_windows()
{
	MemoryScreen screen;
	server::Server the_server{screen};
	TestClient first;
	auto first_connection = connect(the_server, first);
	open_window(first, *first_connection);
	draw(first, *first_connection, 320, 200);
	the_server.compose(1);

	TestClient second;
	auto second_connection = connect(the_server, second);
	open_window(second, *second_connection);
	exchange({{&first, first_connection.get()}, {&second, second_connection.get()}});
	check("two: the first made narrower", first.configured_width == 160 && first.configured_height == 200 && !first.is_activated);
	check("two: the second beside it, focused", second.configured_width == 160 && second.is_activated);
	check("two: focus moved", !first.has_keyboard_focus && second.has_keyboard_focus);

	draw(second, *second_connection, 160, 200);
	the_server.compose(2);
	check("two: the second's pixels on the right", shows_pattern(screen, 160, 160, 200));
	check("two: the first's left half", shows_pattern(screen, 0, 160, 200));

	// the first goes: the second gets the whole screen and the focus stays
	the_server.compose(3);
	check("nothing to do: the daemon may sleep", !the_server.has_work());
	first_connection->client.reset();
	check("a window gone: something to draw", the_server.has_work());
	exchange({{&second, second_connection.get()}});
	check("two: the second widened", second.configured_width == 320 && second.is_activated);
	the_server.compose(4);
	check("two: the second's old picture on the left", shows_pattern(screen, 0, 160, 200));
	check("two: background on the right until it draws again", screen.at(160, 0) == BACKGROUND && screen.at(319, 199) == BACKGROUND);
	close_client(first);
	close_client(second);
}

void test_mistakes()
{
	MemoryScreen screen;
	server::Server the_server{screen};
	TestClient client;
	auto connection = connect(the_server, client);
	open_window(client, *connection);
	// a buffer before the configure was acknowledged: the protocol's error
	const int file = memfd_create("pool", MFD_CLOEXEC);
	check("mistake: pool file", ftruncate(file, 64) == 0);
	auto *const pool = wl_shm_create_pool(client.shm, file, 64);
	auto *const buffer = wl_shm_pool_create_buffer(pool, 0, 4, 4, 16, WL_SHM_FORMAT_XRGB8888);
	wl_surface_attach(client.surface, buffer, 0, 0);
	wl_surface_commit(client.surface);
	exchange({{&client, connection.get()}});
	check("mistake: the connection closed", connection->is_closed);
	const wl_interface *interface = nullptr;
	std::uint32_t id = 0;
	const auto code = wl_display_get_protocol_error(client.display, &interface, &id);
	check("mistake: unconfigured buffer", wl_display_get_error(client.display) == EPROTO && interface == &xdg_surface_interface
		&& code == XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER);
	close(file);
	destroy(buffer);
	destroy(pool);
	close_client(client);
}

} // namespace wayland_server_test::detail

int main()
{
	namespace detail = wayland_server_test::detail;
	detail::test_one_window();
	detail::test_two_windows();
	detail::test_mistakes();
	std::printf("wayland_server: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
