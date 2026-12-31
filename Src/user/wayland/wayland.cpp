// wayland [SECONDS]: the Wayland server (Docs/Wayland.md), a daemon on a
// terminal of its own, whose desktop is its picture of the module display
// (shown while that terminal is). The server core is Src/user/wayland/server;
// here what is QOS's: the screen, the keys of its terminal, the time, and the
// loop. With SECONDS it ends after so long (for trying it out); without, it
// runs until it is ended.
//
// Clients connect to the local socket wayland-0 (connections.h); their
// pools (wl_shm) and the keymap are shared memory, passed beside the bytes
// (shared_memory.h).
//
// Ends with 1 if the screen can't be had (VGA text, no terminal, another
// picture there), 2 if an argument is wrong.
#include "connections.h"
#include "display_screen.h"
#include "keys.h"
#include "server.h"

#include "qos/modules/channels.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/sockets.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/events.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace wayland::daemon::detail {

// An XKB keymap (text), made on the build machine; without it the keyboard
// has no keymap, which most clients refuse
constexpr std::string_view KEYMAP_PATH = "/data/share/wayland/keymap.xkb";

std::uint32_t milliseconds()
{
	const auto now = qos::runtime::clock::monotonic();
	return now ? static_cast<std::uint32_t>(now->count() / 1000000) : 0;
}

std::optional<std::uint32_t> seconds_wanted()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		return std::uint32_t{0};
	}
	const std::string_view word = arguments[0];
	std::uint32_t seconds = 0;
	const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), seconds);
	if (arguments.size() != 1 || error != std::errc{} || end != word.data() + word.size() || seconds == 0) {
		return std::nullopt;
	}
	return seconds;
}

// The keymap with its NUL, as wl_keyboard.keymap sends it; empty if there is none
std::vector<std::byte> read_keymap()
{
	qos::runtime::stream::File file{KEYMAP_PATH, qos::runtime::stream::File::Mode::READ};
	std::vector<std::byte> keymap;
	if (!file.is_open()) {
		return keymap;
	}
	char buffer[4096];
	while (const auto count = file.read(std::span<char>{buffer, sizeof(buffer)})) {
		const auto bytes = std::as_bytes(std::span<const char>{buffer, count});
		keymap.insert(keymap.end(), bytes.begin(), bytes.end());
	}
	if (file.failed()) {
		keymap.clear();
		return keymap;
	}
	keymap.push_back(std::byte{0});
	return keymap;
}

// A key event of the daemon's terminal to the server
void pass_key(server::Server &server, const events::Event &event, bool &is_num_lock_on)
{
	if (event.kind != keyboard::KEY_DOWN && event.kind != keyboard::KEY_UP) {
		return;
	}
	if (event.kind == keyboard::KEY_DOWN && keyboard::key_of(event.data[0]) == keyboard::key::NUM_LOCK
		&& (event.data[0] & keyboard::REPEAT) == 0) {
		is_num_lock_on = !is_num_lock_on;
	}
	const auto code = server::keys::linux_code(keyboard::key_of(event.data[0]));
	if (!code) {
		return;
	}
	server.key(server::KeyChange{
		.code = *code,
		.is_pressed = event.kind == keyboard::KEY_DOWN,
		.modifiers = server::keys::xkb_modifiers(keyboard::modifiers(event.data[1])),
		.locks = server::keys::xkb_locks(is_num_lock_on),
		.milliseconds = milliseconds(),
	});
}

} // namespace wayland::daemon::detail

int main()
{
	namespace detail = wayland::daemon::detail;
	namespace runtime = qos::runtime;
	const auto seconds = detail::seconds_wanted();
	if (!seconds) {
		runtime::println(runtime::stream::err(), "usage: wayland [SECONDS]");
		return 2;
	}
	const auto terminal = channels::terminal_of(channels::OUT);
	auto screen = wayland::daemon::DisplayScreen::open();
	if (!screen || terminal == channels::NOT_A_TERMINAL) {
		runtime::println(runtime::stream::err(), "wayland: no screen to show pictures on (VGA text, or no terminal)");
		return 1;
	}
	wayland::server::Server server{*screen};
	const auto keymap = detail::read_keymap();
	server.set_keymap(keymap);
	auto keys = runtime::Topic::find(keyboard::TOPIC);
	if (!keys || !keys.subscribe(static_cast<std::uint32_t>(terminal))) {
		runtime::println(runtime::stream::err(), "wayland: no keyboard");
	}
	bool is_num_lock_on = channels::is_num_lock_on(channels::IN);	// from here on kept from the keys, as channels does
	server.set_locks(wayland::server::keys::xkb_locks(is_num_lock_on));
	auto connections = wayland::daemon::Connections::listen(server);
	if (!connections) {
		runtime::println(runtime::stream::err(), "wayland: can't listen on {} (another server?)", wayland::daemon::SOCKET_NAME);
		return 1;
	}
	runtime::println("wayland: {}x{} on terminal {}, {}, clients at {}", screen->size().width, screen->size().height,
		static_cast<std::uint32_t>(terminal) + 1, keymap.empty() ? "no keymap" : "with a keymap", wayland::daemon::SOCKET_NAME);
	runtime::stream::out().flush();

	server.compose(detail::milliseconds());	// the background: the picture covers the terminal's text from now on
	if (!screen->is_working()) {
		runtime::println(runtime::stream::err(), "wayland: the module display refused the picture (another one on this terminal?)");
		return 1;
	}
	const auto end = detail::milliseconds() + *seconds * 1000;
	for (;;) {
		const auto left = static_cast<std::int32_t>(end - detail::milliseconds());
		if (*seconds != 0 && left <= 0) {
			break;
		}
		// send_out may drop a client, and its windows: then there is something to draw again
		connections->take_in(server.has_work() ? 0 : *seconds != 0 ? static_cast<std::uint32_t>(left) : sockets::NO_TIME_LIMIT);
		events::Event event;
		while (runtime::Mailbox::receive(event)) {
			detail::pass_key(server, event, is_num_lock_on);
		}
		server.compose(detail::milliseconds());
		connections->send_out();
	}
	return 0;
}
