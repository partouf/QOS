// waytest: the Wayland server (sbin/wayland, Docs/Wayland.md) from a
// client's side on QOS: the one running (startup's), else one it starts
// and ends; connects to its local socket and speaks the protocol with
// the same protocol code (Src/user/wayland/protocol), no libwayland, no
// POSIX. Checks the globals, the output's mode, a window
// configured to the whole screen and acknowledged, a picture in a pool of
// shared memory shown (its token passed beside the bytes), the pool grown
// and a second picture from the new part, the keymap (when the server has
// one), and that a request to an object that isn't there ends the
// connection with wl_display's error. Then, where the test disk has it
// (64-bit), the Linux client data/test/linux_wayland
// (Src/user/linux/tests/wayland.c) through bin/linux, against the same
// server. Prints each check; the exit code is the number that failed.
#include "protocol.h"
#include "wire.h"

#include "qos/modules/display.h"
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"
#include "qos/runtime/print.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace waytest::detail {

namespace protocol = wayland::protocol;
namespace wire = wayland::wire;

constexpr std::string_view SERVER = "sbin/wayland";	// started here only when none runs (startup starts it)
constexpr std::string_view SERVER_SECONDS = "20";	// at most: ended when the checks are done
constexpr std::string_view LINUX = "bin/linux";
constexpr std::string_view LINUX_CLIENT = "/data/test/linux_wayland";
constexpr std::uint32_t LINUX_CLIENT_MS = 15000;	// loading its libraries from the data partition included
constexpr std::string_view SOCKET_NAME = "/run/wayland-0";	// the server's (Src/user/wayland/connections.h)
constexpr std::uint32_t CONNECT_TRIES = 100;
constexpr std::uint32_t CONNECT_REST = 20000;	// microseconds
constexpr std::uint32_t WAIT_MS = 2000;		// for an answer
constexpr std::uintptr_t POOL_AT = 0x0C000000;	// the pool's block
constexpr std::uintptr_t KEYMAP_AT = 0x0B000000;	// the server's keymap
constexpr std::uint32_t SHOWN_MS = 1000;	// how long the second picture stays (for a screenshot)
constexpr std::string_view KEYMAP_PATH = "/data/share/wayland/keymap.xkb";	// the server's (Src/user/wayland/wayland.cpp)
constexpr std::size_t MOST_PASSED_AT_ONCE = 28;

std::uint32_t failed = 0;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("waytest: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

struct Global {
	std::uint32_t name;
	std::string interface;
	std::uint32_t version;
};

// The client's side of the connection: its objects' interfaces, what came
class Connection {
public:
	explicit Connection(const sockets::Stream stream) : stream_{stream} { add(wire::ObjectId{1}, protocol::wl_display::interface); }

	void add(const wire::ObjectId id, const wire::Interface &interface)
	{
		if (interfaces_.size() <= static_cast<std::uint32_t>(id)) {
			interfaces_.resize(static_cast<std::uint32_t>(id) + 1, nullptr);
		}
		interfaces_[static_cast<std::uint32_t>(id)] = &interface;
	}

	wire::Output &out() { return out_; }

	// A handle for a request that passes this
	wire::Handle pass(const fs::Passed &passed)
	{
		to_pass_.push_back(passed);
		return wire::Handle{static_cast<std::uint32_t>(to_pass_.size() - 1)};
	}

	// What a handle of an event stands for
	const fs::Passed &came(const wire::Handle handle) const { return came_[static_cast<std::uint32_t>(handle)]; }

	// All that is written; the things the handles stand for ride on its first byte
	bool send()
	{
		std::vector<fs::Passed> things;
		for (const auto handle : out_.handles) {
			things.push_back(to_pass_[static_cast<std::uint32_t>(handle)]);
		}
		std::span<const std::byte> left{out_.bytes};
		while (!left.empty()) {
			const auto sent = things.empty() ? fs::send(stream_, left) : fs::send(stream_, left, things);
			if (sent == fs::NO_SIZE) {
				return false;
			}
			if (sent == fs::NOT_YET) {
				std::array things{sockets::WaitFor{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream_), sockets::WRITABLE, 0}};
				static_cast<void>(fs::wait_sockets(things, WAIT_MS));
				continue;
			}
			if (sent == fs::NOT_PASSED) {
				return false;
			}
			left = left.subspan(sent);
			things.clear();
		}
		out_.bytes.clear();
		out_.handles.clear();
		return true;
	}

	// Events until handle says it has what it waited for (true), the end,
	// or nothing for WAIT_MS; handle gets each event's object, interface,
	// opcode and arguments
	template <typename Handle>
	bool receive_until(Handle handle)
	{
		while (true) {
			while (const auto message = next()) {
				std::array<wire::Argument, protocol::MOST_ARGUMENTS> arguments{};
				const auto *const interface = interface_of(message->header.object);
				const auto used = interface != nullptr
					? wire::decode_event(*interface, message->header.opcode, message->body, waiting_, arguments)
					: std::unexpected{wire::WireError::BAD_SIZE};
				if (!used) {
					qos::runtime::println("waytest: an event that can't be read");
					return false;
				}
				waiting_.erase(waiting_.begin(), waiting_.begin() + *used);
				const bool is_done = handle(message->header.object, *interface, message->header.opcode, std::span{arguments});
				bytes_.erase(bytes_.begin(), bytes_.begin() + message->header.size);
				if (is_done) {
					return true;
				}
			}
			if (is_ended_) {
				return false;
			}
			std::array things{sockets::WaitFor{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream_), sockets::READABLE, 0}};
			if (fs::wait_sockets(things, WAIT_MS) == 0) {
				return false;
			}
			std::array<std::byte, 4096> buffer;
			std::array<fs::Passed, MOST_PASSED_AT_ONCE> passed;
			std::uint32_t passed_count = 0;
			const auto count = fs::receive(stream_, buffer, passed, passed_count);
			for (std::size_t i = 0; i < std::min<std::size_t>(passed_count, passed.size()); ++i) {
				came_.push_back(passed[i]);
				waiting_.push_back(wire::Handle{static_cast<std::uint32_t>(came_.size() - 1)});
			}
			if (count == 0 || count == fs::NO_SIZE) {
				is_ended_ = true;
			} else if (count != fs::NOT_YET) {
				bytes_.insert(bytes_.end(), buffer.begin(), buffer.begin() + count);
			}
		}
	}

	bool is_ended() const { return is_ended_; }

private:
	std::optional<wire::Message> next() const
	{
		const auto message = wire::first_message(bytes_);
		return message && *message ? **message : std::optional<wire::Message>{};
	}

	const wire::Interface *interface_of(const wire::ObjectId id) const
	{
		const auto index = static_cast<std::uint32_t>(id);
		return index < interfaces_.size() ? interfaces_[index] : nullptr;
	}

	sockets::Stream stream_;
	std::vector<const wire::Interface *> interfaces_;
	std::vector<std::byte> bytes_;
	std::vector<fs::Passed> came_;
	std::vector<wire::Handle> waiting_;	// came and not yet in an event
	std::vector<fs::Passed> to_pass_;
	wire::Output out_;
	bool is_ended_ = false;
};

std::optional<sockets::Stream> connect(const std::uint32_t tries)
{
	for (std::uint32_t i = 0; i < tries; ++i) {
		sockets::Stream stream = sockets::Stream::NONE;
		if (fs::open_socket(SOCKET_NAME, stream) == 0) {
			return stream;
		}
		qos::runtime::rest(CONNECT_REST);
	}
	return std::nullopt;
}

bool is(const wire::Interface &interface, const wire::Interface &expected)
{
	return &interface == &expected;
}

// A sync: what comes until its callback is done
template <typename Handle>
bool round_trip(Connection &connection, const wire::ObjectId callback, Handle handle)
{
	connection.add(callback, protocol::wl_callback::interface);
	if (!protocol::wl_display::requests::sync(connection.out(), wire::ObjectId{1}, callback) || !connection.send()) {
		return false;
	}
	return connection.receive_until([&](const wire::ObjectId object, const wire::Interface &interface, const std::uint16_t opcode,
						 const std::span<const wire::Argument> arguments) {
		if (object == callback) {
			return true;
		}
		handle(object, interface, opcode, arguments);
		return false;
	});
}

// A picture of width by height at pixels: two gradients, the second the first turned around
void draw(const std::span<std::uint32_t> pixels, const std::uint32_t width, const std::uint32_t height, const bool is_turned)
{
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const auto across = x * 255 / width;
			const auto down = y * 255 / height;
			pixels[static_cast<std::size_t>(y) * width + x] = is_turned ? (down << 16 | across << 8 | 0x40) : (across << 16 | down << 8 | 0x80);
		}
	}
}

struct Shown {
	bool is_released = false;	// the buffer
	bool is_done = false;		// the frame callback
	bool has_error = false;
};

// buffer on surface, whole, with a frame callback; until the server has
// released the buffer and said the frame is done
Shown show(Connection &connection, const wire::ObjectId surface, const wire::ObjectId buffer, const wire::ObjectId frame,
	const std::int32_t width, const std::int32_t height)
{
	namespace requests = protocol::wl_surface::requests;
	auto &out = connection.out();
	connection.add(frame, protocol::wl_callback::interface);
	Shown shown;
	if (!requests::attach(out, surface, buffer, 0, 0) || !requests::damage_buffer(out, surface, 0, 0, width, height)
		|| !requests::frame(out, surface, frame) || !requests::commit(out, surface) || !connection.send()) {
		return shown;
	}
	static_cast<void>(connection.receive_until(
		[&](const wire::ObjectId object, const wire::Interface &interface, const std::uint16_t opcode, std::span<const wire::Argument>) {
			shown.is_released = shown.is_released || (object == buffer && opcode == 0);
			shown.is_done = shown.is_done || object == frame;
			shown.has_error = shown.has_error || (is(interface, protocol::wl_display::interface) && opcode == 0);
			return (shown.is_released && shown.is_done) || shown.has_error;
		}));
	return shown;
}

void pause(const std::uint32_t milliseconds)
{
	const auto now = [] {
		const auto time = qos::runtime::clock::monotonic();
		return time ? static_cast<std::uint64_t>(time->count()) / 1000000 : 0;
	};
	const auto end = now() + milliseconds;
	while (now() < end) {
		qos::runtime::rest(CONNECT_REST);
	}
}

// The program's exit code once it ended; nullopt if it didn't within milliseconds
std::optional<std::uint32_t> wait_for(const std::uint32_t program, const std::uint32_t milliseconds)
{
	for (std::uint32_t waited = 0; waited < milliseconds; waited += CONNECT_REST / 1000) {
		const auto status = qos::runtime::status(program);
		if (status.status == qos::run::Status::ENDED) {
			return status.exit_code;
		}
		if (status.status == qos::run::Status::NO_PROGRAM) {
			return std::nullopt;
		}
		pause(CONNECT_REST / 1000);
	}
	return std::nullopt;
}

bool has_file(const std::string_view path)
{
	return qos::runtime::stream::File{path, qos::runtime::stream::File::Mode::READ}.is_open();
}


} // namespace waytest::detail

int main()
{
	namespace detail = waytest::detail;
	namespace protocol = wayland::protocol;
	namespace wire = wayland::wire;

	// the one running (startup's), else one of its own, ended at the end
	auto stream = detail::connect(1);
	std::optional<std::uint32_t> server;
	if (stream) {
		qos::runtime::println("waytest: a server was running");
	} else {
		if (const auto started = qos::runtime::run(detail::SERVER, {detail::SERVER_SECONDS}, qos::run::Sharing::ALLOWED)) {
			server = *started;
		}
		detail::check("the server started", server.has_value());
		stream = detail::connect(detail::CONNECT_TRIES);
	}
	detail::check("connected", stream.has_value());
	if (!stream) {
		return static_cast<int>(detail::failed);
	}
	detail::Connection connection{*stream};

	// the globals
	std::vector<detail::Global> globals;
	connection.add(wire::ObjectId{2}, protocol::wl_registry::interface);
	static_cast<void>(protocol::wl_display::requests::get_registry(connection.out(), wire::ObjectId{1}, wire::ObjectId{2}));
	const bool has_globals = detail::round_trip(connection, wire::ObjectId{3},
		[&](wire::ObjectId, const wire::Interface &interface, const std::uint16_t opcode, const std::span<const wire::Argument> arguments) {
			if (detail::is(interface, protocol::wl_registry::interface) && opcode == 0) {
				globals.push_back({arguments[0].value, std::string{arguments[1].text}, arguments[2].value});
			}
		});
	const auto find = [&globals](const std::string_view name) {
		const auto found = std::ranges::find(globals, name, &detail::Global::interface);
		return found != globals.end() ? found->name : 0;
	};
	detail::check("the globals", has_globals && find("wl_compositor") != 0 && find("wl_shm") != 0 && find("xdg_wm_base") != 0
		&& find("wl_output") != 0 && find("wl_seat") != 0);

	// a window: compositor 4, xdg_wm_base 5, output 6, surface 7, xdg_surface 8, toplevel 9
	auto &out = connection.out();
	const wire::ObjectId compositor{4}, wm_base{5}, output{6}, surface{7}, xdg_surface{8}, toplevel{9};
	connection.add(compositor, protocol::wl_compositor::interface);
	connection.add(wm_base, protocol::xdg_wm_base::interface);
	connection.add(output, protocol::wl_output::interface);
	connection.add(surface, protocol::wl_surface::interface);
	connection.add(xdg_surface, protocol::xdg_surface::interface);
	connection.add(toplevel, protocol::xdg_toplevel::interface);
	const bool is_written = protocol::wl_registry::requests::bind(out, wire::ObjectId{2}, find("wl_compositor"), {"wl_compositor", 4, compositor})
		&& protocol::wl_registry::requests::bind(out, wire::ObjectId{2}, find("xdg_wm_base"), {"xdg_wm_base", 5, wm_base})
		&& protocol::wl_registry::requests::bind(out, wire::ObjectId{2}, find("wl_output"), {"wl_output", 4, output})
		&& protocol::wl_compositor::requests::create_surface(out, compositor, surface)
		&& protocol::xdg_wm_base::requests::get_xdg_surface(out, wm_base, xdg_surface, surface)
		&& protocol::xdg_surface::requests::get_toplevel(out, xdg_surface, toplevel)
		&& protocol::xdg_toplevel::requests::set_title(out, toplevel, "waytest")
		&& protocol::wl_surface::requests::commit(out, surface);
	std::int32_t mode_width = 0, mode_height = 0, window_width = -1, window_height = -1;
	std::uint32_t serial = 0;
	const bool has_window = is_written && detail::round_trip(connection, wire::ObjectId{10},
		[&](wire::ObjectId, const wire::Interface &interface, const std::uint16_t opcode, const std::span<const wire::Argument> arguments) {
			if (detail::is(interface, protocol::wl_output::interface) && opcode == 1) {	// mode
				mode_width = static_cast<std::int32_t>(arguments[1].value);
				mode_height = static_cast<std::int32_t>(arguments[2].value);
			} else if (detail::is(interface, protocol::xdg_toplevel::interface) && opcode == 0) {	// configure
				window_width = static_cast<std::int32_t>(arguments[0].value);
				window_height = static_cast<std::int32_t>(arguments[1].value);
			} else if (detail::is(interface, protocol::xdg_surface::interface) && opcode == 0) {	// configure
				serial = arguments[0].value;
			}
		});
	display::Info screen{};
	static_cast<void>(display::info(screen));
	detail::check("the output is the screen", has_window && mode_width == static_cast<std::int32_t>(screen.width)
		&& mode_height == static_cast<std::int32_t>(screen.height));
	detail::check("the window configured to the whole screen", window_width == mode_width && window_height == mode_height && serial != 0);

	static_cast<void>(protocol::xdg_surface::requests::ack_configure(out, xdg_surface, serial));
	static_cast<void>(protocol::wl_surface::requests::commit(out, surface));
	bool has_error = false;
	const bool is_acknowledged = detail::round_trip(connection, wire::ObjectId{11},
		[&](wire::ObjectId, const wire::Interface &interface, const std::uint16_t opcode, std::span<const wire::Argument>) {
			has_error = has_error || (detail::is(interface, protocol::wl_display::interface) && opcode == 0);
		});
	detail::check("the configure acknowledged", is_acknowledged && !has_error);

	// a picture in a pool of shared memory: shm 12, pool 13, buffers 14 and
	// 16, frame callbacks 15 and 17; the pool holds one picture, then two
	const wire::ObjectId shm{12}, pool{13}, first_buffer{14}, first_frame{15}, second_buffer{16}, second_frame{17};
	const auto width = static_cast<std::uint32_t>(window_width), height = static_cast<std::uint32_t>(window_height);
	const auto picture_bytes = width * height * 4;
	const auto picture_pages = (picture_bytes + qos::runtime::PAGE_SIZE - 1) / qos::runtime::PAGE_SIZE;
	const auto token = qos::runtime::make_token();
	const bool is_mapped = token != 0 && is_acknowledged
		&& qos::runtime::map_shared_pages(detail::POOL_AT, picture_pages, token) == qos::runtime::SharedMapping::MAPPED;
	const auto for_server = is_mapped ? qos::runtime::derive_token(token, qos::syscall::Protection::READ_ONLY) : 0;
	detail::check("a block for the pool", for_server != 0);
	if (for_server != 0) {
		auto *const pixels = reinterpret_cast<std::uint32_t *>(detail::POOL_AT);
		detail::draw({pixels, std::size_t{width} * height}, width, height, false);
		connection.add(shm, protocol::wl_shm::interface);
		connection.add(pool, protocol::wl_shm_pool::interface);
		connection.add(first_buffer, protocol::wl_buffer::interface);
		connection.add(second_buffer, protocol::wl_buffer::interface);
		const auto fd = connection.pass({.kind = fs::PassedKind::MEMORY, .number = for_server, .pages = picture_pages});
		const bool is_pool_written = protocol::wl_registry::requests::bind(out, wire::ObjectId{2}, find("wl_shm"), {"wl_shm", 1, shm})
			&& protocol::wl_shm::requests::create_pool(out, shm, pool, fd, static_cast<std::int32_t>(picture_bytes))
			&& protocol::wl_shm_pool::requests::create_buffer(out, pool, first_buffer, 0, window_width, window_height,
				window_width * 4, protocol::wl_shm::Format::XRGB8888);
		const auto first = is_pool_written ? detail::show(connection, surface, first_buffer, first_frame, window_width, window_height)
						    : detail::Shown{};
		detail::check("a picture from the pool: released, frame done", first.is_released && first.is_done && !first.has_error);

		// grown: the block first, then the pool
		const bool is_grown = qos::runtime::map_shared_pages(detail::POOL_AT, picture_pages * 2, token) == qos::runtime::SharedMapping::MAPPED;
		const auto second_at = picture_pages * qos::runtime::PAGE_SIZE;
		detail::draw({pixels + second_at / 4, std::size_t{width} * height}, width, height, true);
		const bool is_resize_written = is_grown
			&& protocol::wl_shm_pool::requests::resize(out, pool, static_cast<std::int32_t>(second_at + picture_bytes))
			&& protocol::wl_shm_pool::requests::create_buffer(out, pool, second_buffer, static_cast<std::int32_t>(second_at),
				window_width, window_height, window_width * 4, protocol::wl_shm::Format::XRGB8888);
		const auto second = is_resize_written
			? detail::show(connection, surface, second_buffer, second_frame, window_width, window_height) : detail::Shown{};
		detail::check("the pool grown, a picture from its new part", second.is_released && second.is_done && !second.has_error);
		qos::runtime::println("waytest: showing the second picture");
		qos::runtime::stream::out().flush();
		detail::pause(detail::SHOWN_MS);
	}

	// the keymap: seat 18, keyboard 19
	const wire::ObjectId seat{18}, keyboard{19};
	connection.add(seat, protocol::wl_seat::interface);
	connection.add(keyboard, protocol::wl_keyboard::interface);
	static_cast<void>(protocol::wl_registry::requests::bind(out, wire::ObjectId{2}, find("wl_seat"), {"wl_seat", 7, seat}));
	static_cast<void>(protocol::wl_seat::requests::get_keyboard(out, seat, keyboard));
	bool has_keymap = false, is_keymap_readable = false;
	static_cast<void>(detail::round_trip(connection, wire::ObjectId{20},
		[&](const wire::ObjectId object, const wire::Interface &, const std::uint16_t opcode, const std::span<const wire::Argument> arguments) {
			if (object != keyboard || opcode != 0) {	// keymap
				return;
			}
			has_keymap = true;
			const auto &passed = connection.came(wire::Handle{arguments[1].value});
			const auto size = arguments[2].value;
			const std::string_view start = "xkb_keymap";
			is_keymap_readable = passed.kind == fs::PassedKind::MEMORY && size > start.size()
				&& std::uint64_t{passed.pages} * qos::runtime::PAGE_SIZE >= size
				&& qos::runtime::map_shared_pages(detail::KEYMAP_AT, passed.pages, passed.number) == qos::runtime::SharedMapping::MAPPED
				&& std::string_view{reinterpret_cast<const char *>(detail::KEYMAP_AT), size}.starts_with(start);
		}));
	if (detail::has_file(detail::KEYMAP_PATH)) {
		detail::check("the keymap, in shared memory", has_keymap && is_keymap_readable);
	} else {
		detail::check("no keymap (the server has none)", !has_keymap);
	}

	// a request to an object that isn't there: the error, then the end
	static_cast<void>(protocol::wl_surface::requests::commit(out, wire::ObjectId{99}));
	static_cast<void>(connection.send());
	std::uint32_t error_code = 0xFFFFFFFF;
	static_cast<void>(connection.receive_until(
		[&](wire::ObjectId, const wire::Interface &interface, const std::uint16_t opcode, const std::span<const wire::Argument> arguments) {
			if (detail::is(interface, protocol::wl_display::interface) && opcode == 0) {
				error_code = arguments[1].value;
				qos::runtime::println("waytest: the server says: {}", arguments[2].text);
			}
			return false;
		}));
	detail::check("an unknown object: the error", error_code == static_cast<std::uint32_t>(protocol::wl_display::Error::INVALID_OBJECT));
	detail::check("then the end", connection.is_ended());
	static_cast<void>(fs::close_socket(*stream));

	if (detail::has_file(detail::LINUX_CLIENT)) {
		const auto client = qos::runtime::run(detail::LINUX, {detail::LINUX_CLIENT}, qos::run::Sharing::ONLY);
		const auto exit_code = client ? detail::wait_for(*client, detail::LINUX_CLIENT_MS) : std::nullopt;
		detail::check("the Linux client (linux_wayland): none failed", exit_code == 0u);
	}
	if (server) {
		static_cast<void>(qos::runtime::end(*server));
	}
	qos::runtime::println("waytest: {} failed", detail::failed);
	return static_cast<int>(detail::failed);
}
