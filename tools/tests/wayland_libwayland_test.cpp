// The Wayland server's protocol code against the real thing: libwayland-client
// of the build machine on one end of a socketpair, wire.cpp and the generated
// code (Src/user/wayland/protocol) as the server on the other. What the client
// sends is decoded and its values checked; what the server writes must reach
// the client's listeners. File descriptors travel as SCM_RIGHTS here, the
// handles beside the bytes. Not among the default tests: it needs
// libwayland-dev (tools/tests/run.sh wayland_libwayland).
#include "protocol.h"
#include "wire.h"

#include <wayland-client.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

namespace wayland_libwayland_test::detail {

namespace protocol = wayland::protocol;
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

// The server's end: bytes and descriptors as they came, file descriptors as Handles
struct ServerEnd {
	int socket;
	std::vector<std::byte> bytes;
	std::vector<wire::Handle> handles;

	// Everything the client has sent so far
	void receive()
	{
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
				return;
			}
			bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + got);
			for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
				if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS) {
					const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
					for (std::size_t i = 0; i < count; ++i) {
						int descriptor;
						std::memcpy(&descriptor, CMSG_DATA(header) + i * sizeof(int), sizeof(int));
						handles.push_back(wire::Handle{static_cast<std::uint32_t>(descriptor)});
					}
				}
			}
		}
	}

	void send(const wire::Output &out)
	{
		iovec part{const_cast<std::byte *>(out.bytes.data()), out.bytes.size()};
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
	}
};

// A decoded request: which object, which interface's opcode, its arguments
struct Request {
	wire::ObjectId object;
	std::uint16_t opcode;
	std::array<wire::Argument, protocol::MOST_ARGUMENTS> arguments;
};

// The server's idea of which object is which (the client numbers them itself)
struct Objects {
	std::vector<const wire::Interface *> by_id{nullptr, &protocol::wl_display::interface};

	void add(const wire::ObjectId id, const wire::Interface &interface)
	{
		const auto index = static_cast<std::uint32_t>(id);
		if (by_id.size() <= index) {
			by_id.resize(index + 1);
		}
		by_id[index] = &interface;
	}

	const wire::Interface *find(const wire::ObjectId id) const
	{
		const auto index = static_cast<std::uint32_t>(id);
		return index < by_id.size() ? by_id[index] : nullptr;
	}
};

// Takes the received messages apart; each NEW_ID of a known interface is added to objects
std::vector<Request> decode_all(ServerEnd &end, Objects &objects)
{
	std::vector<Request> requests;
	std::span<const std::byte> left{end.bytes};
	std::span<const wire::Handle> handles{end.handles};
	while (true) {
		const auto message = wire::first_message(left);
		check("decode: whole messages", message.has_value());
		if (!message || !*message) {
			break;
		}
		const auto &[header, body] = **message;
		const auto *interface = objects.find(header.object);
		check("decode: a known object", interface != nullptr);
		if (!interface) {
			break;
		}
		Request request{.object = header.object, .opcode = header.opcode, .arguments = {}};
		const auto used = wire::decode_request(*interface, header.opcode, body, handles, request.arguments);
		check("decode: decoded", used.has_value());
		if (!used) {
			break;
		}
		handles = handles.subspan(*used);
		const auto &spec = interface->requests[header.opcode];
		for (std::size_t i = 0; i < spec.arguments.size(); ++i) {
			if (spec.arguments[i].type != wire::ArgumentType::NEW_ID) {
				continue;
			}
			const auto id = wire::ObjectId{request.arguments[i].value};
			if (spec.arguments[i].interface) {
				objects.add(id, *spec.arguments[i].interface);
			} else if (request.arguments[i].text == "wl_compositor") {
				objects.add(id, protocol::wl_compositor::interface);
			} else if (request.arguments[i].text == "wl_shm") {
				objects.add(id, protocol::wl_shm::interface);
			} else if (request.arguments[i].text == "wl_seat") {
				objects.add(id, protocol::wl_seat::interface);
			}
		}
		requests.push_back(request);
		left = left.subspan(header.size);
	}
	check("decode: every handle used", handles.empty());
	end.bytes.erase(end.bytes.begin(), end.bytes.end() - static_cast<std::ptrdiff_t>(left.size()));
	end.handles.clear();
	return requests;
}

struct ClientState {
	std::vector<std::string> globals;
	std::vector<std::uint32_t> formats;
	bool is_done = false;
	std::uint32_t done_data = 0;
	bool is_released = false;
	std::string keymap;
	std::uint32_t keymap_format = 0;
};

void on_global(void *data, wl_registry *, const std::uint32_t name, const char *interface, const std::uint32_t version)
{
	static_cast<ClientState *>(data)->globals.push_back(std::to_string(name) + " " + interface + " " + std::to_string(version));
}

void on_global_remove(void *, wl_registry *, std::uint32_t) {}

constexpr wl_registry_listener REGISTRY_LISTENER{on_global, on_global_remove};

void on_done(void *data, wl_callback *, const std::uint32_t callback_data)
{
	auto &state = *static_cast<ClientState *>(data);
	state.is_done = true;
	state.done_data = callback_data;
}

constexpr wl_callback_listener CALLBACK_LISTENER{on_done};

void on_format(void *data, wl_shm *, const std::uint32_t format)
{
	static_cast<ClientState *>(data)->formats.push_back(format);
}

constexpr wl_shm_listener SHM_LISTENER{on_format};

void on_release(void *data, wl_buffer *)
{
	static_cast<ClientState *>(data)->is_released = true;
}

constexpr wl_buffer_listener BUFFER_LISTENER{on_release};

void on_keymap(void *data, wl_keyboard *, const std::uint32_t format, const std::int32_t descriptor, const std::uint32_t size)
{
	auto &state = *static_cast<ClientState *>(data);
	state.keymap_format = format;
	std::string text(size, '\0');
	check("client: keymap read", pread(descriptor, text.data(), size, 0) == static_cast<ssize_t>(size));
	state.keymap = text;
	close(descriptor);
}

void on_enter(void *, wl_keyboard *, std::uint32_t, wl_surface *, wl_array *) {}
void on_leave(void *, wl_keyboard *, std::uint32_t, wl_surface *) {}
void on_key(void *, wl_keyboard *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
void on_modifiers(void *, wl_keyboard *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
void on_repeat_info(void *, wl_keyboard *, std::int32_t, std::int32_t) {}

constexpr wl_keyboard_listener KEYBOARD_LISTENER{on_keymap, on_enter, on_leave, on_key, on_modifiers, on_repeat_info};

int make_file(const std::string_view contents)
{
	const int descriptor = memfd_create("wayland_test", MFD_CLOEXEC);
	check("memfd", descriptor >= 0 && write(descriptor, contents.data(), contents.size()) == static_cast<ssize_t>(contents.size()));
	return descriptor;
}

void run()
{
	int sockets[2];
	check("socketpair", socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	ServerEnd server{.socket = sockets[1], .bytes = {}, .handles = {}};
	Objects objects;
	ClientState state;

	auto *display = wl_display_connect_to_fd(sockets[0]);
	check("client: connected", display != nullptr);
	auto *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &REGISTRY_LISTENER, &state);
	auto *sync = wl_display_sync(display);
	wl_callback_add_listener(sync, &CALLBACK_LISTENER, &state);
	check("client: flushed", wl_display_flush(display) >= 0);

	server.receive();
	auto requests = decode_all(server, objects);
	check("get_registry and sync", requests.size() == 2);
	check("get_registry", requests.size() == 2 && requests[0].object == wire::ObjectId{1} && requests[0].opcode == 1
		&& requests[0].arguments[0].value == 2);
	check("sync", requests.size() == 2 && requests[1].opcode == 0 && requests[1].arguments[0].value == 3);

	wire::Output out;
	check("global 1", protocol::wl_registry::events::global(out, wire::ObjectId{2}, 1, "wl_compositor", 6));
	check("global 2", protocol::wl_registry::events::global(out, wire::ObjectId{2}, 2, "wl_shm", 1));
	check("global 3", protocol::wl_registry::events::global(out, wire::ObjectId{2}, 3, "wl_seat", 9));
	check("done", protocol::wl_callback::events::done(out, wire::ObjectId{3}, 4242));
	check("delete_id", protocol::wl_display::events::delete_id(out, wire::ObjectId{1}, 3));
	server.send(out);
	while (!state.is_done && wl_display_dispatch(display) > 0) {
	}
	check("client: globals", state.globals == std::vector<std::string>{"1 wl_compositor 6", "2 wl_shm 1", "3 wl_seat 9"});
	check("client: sync done", state.is_done && state.done_data == 4242);
	wl_callback_destroy(sync);

	// binding, a surface, a pool from a file, a buffer, the usual commit
	auto *compositor = static_cast<wl_compositor *>(wl_registry_bind(registry, 1, &wl_compositor_interface, 4));
	auto *shm = static_cast<wl_shm *>(wl_registry_bind(registry, 2, &wl_shm_interface, 1));
	wl_shm_add_listener(shm, &SHM_LISTENER, &state);
	auto *seat = static_cast<wl_seat *>(wl_registry_bind(registry, 3, &wl_seat_interface, 7));
	auto *keyboard = wl_seat_get_keyboard(seat);
	wl_keyboard_add_listener(keyboard, &KEYBOARD_LISTENER, &state);
	auto *surface = wl_compositor_create_surface(compositor);
	const int pool_file = make_file(std::string(64 * 48 * 4, '\x7f'));
	auto *pool = wl_shm_create_pool(shm, pool_file, 64 * 48 * 4);
	auto *buffer = wl_shm_pool_create_buffer(pool, 0, 64, 48, 64 * 4, WL_SHM_FORMAT_XRGB8888);
	wl_buffer_add_listener(buffer, &BUFFER_LISTENER, &state);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 1, 2, 30, 40);
	auto *frame = wl_surface_frame(surface);
	wl_callback_add_listener(frame, &CALLBACK_LISTENER, &state);
	wl_surface_commit(surface);
	check("client: flushed again", wl_display_flush(display) >= 0);
	close(pool_file);

	server.receive();
	check("server: one descriptor came", server.handles.size() == 1);
	requests = decode_all(server, objects);
	check("eleven requests", requests.size() == 11);
	if (requests.size() == 11) {
		const auto &bind = requests[0];
		check("bind compositor", bind.object == wire::ObjectId{2} && bind.opcode == 0 && bind.arguments[0].value == 1
			&& bind.arguments[1].text == "wl_compositor" && bind.arguments[1].version == 4);
		const auto shm_id = wire::ObjectId{requests[1].arguments[1].value};
		const auto seat_id = wire::ObjectId{requests[2].arguments[1].value};
		check("bind shm", requests[1].arguments[0].value == 2 && requests[1].arguments[1].text == "wl_shm");
		check("bind seat", requests[2].arguments[1].text == "wl_seat" && requests[2].arguments[1].version == 7);
		const auto &keyboard_request = requests[3];
		check("get_keyboard", keyboard_request.object == seat_id && keyboard_request.opcode == 1);
		check("create_surface", requests[4].object == wire::ObjectId{bind.arguments[1].value} && requests[4].opcode == 0);
		const auto &create_pool = requests[5];
		check("create_pool", create_pool.object == shm_id && create_pool.opcode == 0
			&& create_pool.arguments[2].value == 64 * 48 * 4);
		const auto &create_buffer = requests[6];
		check("create_buffer", create_buffer.opcode == 0 && create_buffer.arguments[1].value == 0 && create_buffer.arguments[2].value == 64
			&& create_buffer.arguments[3].value == 48 && create_buffer.arguments[4].value == 256
			&& create_buffer.arguments[5].value == static_cast<std::uint32_t>(protocol::wl_shm::Format::XRGB8888));
		const auto &attach = requests[7];
		check("attach", attach.opcode == 1 && attach.arguments[0].value == create_buffer.arguments[0].value);
		const auto &damage = requests[8];
		check("damage_buffer", damage.opcode == 9 && damage.arguments[0].value == 1 && damage.arguments[1].value == 2
			&& damage.arguments[2].value == 30 && damage.arguments[3].value == 40);
		check("frame", requests[9].opcode == 3);
		check("commit", requests[10].opcode == 6 && requests[10].object == attach.object
			&& attach.object == wire::ObjectId{requests[4].arguments[0].value});

		// the pool's descriptor came beside the bytes, and is the client's file
		const int received = static_cast<int>(create_pool.arguments[1].value);
		std::array<char, 4> start{};
		check("pool: its file", pread(received, start.data(), start.size(), 0) == 4 && start[0] == '\x7f');
		close(received);

		// formats, a keymap with its descriptor, the buffer released, the frame done
		wire::Output answer;
		check("format argb", protocol::wl_shm::events::format(answer, shm_id, protocol::wl_shm::Format::ARGB8888));
		check("format xrgb", protocol::wl_shm::events::format(answer, shm_id, protocol::wl_shm::Format::XRGB8888));
		const std::string_view keymap_text{"xkb_keymap { };"};
		const int keymap_file = make_file(std::string{keymap_text} + '\0');
		check("keymap", protocol::wl_keyboard::events::keymap(answer, wire::ObjectId{keyboard_request.arguments[0].value},
			protocol::wl_keyboard::KeymapFormat::XKB_V1,
			wire::Handle{static_cast<std::uint32_t>(keymap_file)}, static_cast<std::uint32_t>(keymap_text.size() + 1)));
		check("release", protocol::wl_buffer::events::release(answer, wire::ObjectId{create_buffer.arguments[0].value}));
		state.is_done = false;
		check("frame done", protocol::wl_callback::events::done(answer, wire::ObjectId{requests[9].arguments[0].value}, 16));
		server.send(answer);
		close(keymap_file);
		while (!state.is_done && wl_display_dispatch(display) > 0) {
		}
		check("client: formats", state.formats == std::vector<std::uint32_t>{WL_SHM_FORMAT_ARGB8888, WL_SHM_FORMAT_XRGB8888});
		check("client: keymap", state.keymap_format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1
			&& state.keymap == std::string{keymap_text} + '\0');
		check("client: released", state.is_released);
		check("client: frame done", state.is_done && state.done_data == 16);
	}

	wl_callback_destroy(frame);
	wl_buffer_destroy(buffer);
	wl_shm_pool_destroy(pool);
	wl_surface_destroy(surface);
	wl_keyboard_destroy(keyboard);
	wl_seat_destroy(seat);
	wl_shm_destroy(shm);
	wl_compositor_destroy(compositor);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);
	close(sockets[1]);
}

} // namespace wayland_libwayland_test::detail

int main()
{
	namespace detail = wayland_libwayland_test::detail;
	detail::run();
	std::printf("wayland_libwayland: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
