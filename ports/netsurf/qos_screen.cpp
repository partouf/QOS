// NetSurf on QOS: the screen and the keyboard (qos_screen.h)
#include "qos_screen.h"

#include "qos/modules/channels.h"
#include "qos/modules/display.h"
#include "qos/modules/keyboard.h"
#include "qos/runtime/events.h"

#include <span>

namespace qos_screen::detail {

qos::runtime::Topic keys;
bool is_listening = false;

bool listen()
{
	if (is_listening) {
		return true;
	}
	const auto terminal = channels::terminal_of(channels::OUT);
	auto topic = qos::runtime::Topic::find(keyboard::TOPIC);
	if (terminal == channels::NOT_A_TERMINAL || !topic || !topic.subscribe(static_cast<std::uint32_t>(terminal))) {
		return false;
	}
	keys = std::move(topic);
	is_listening = true;
	return true;
}

// The next key event that waits, if any
bool next_key(int &is_down, std::uint32_t &key)
{
	events::Event event{};
	while (qos::runtime::Mailbox::receive(event)) {
		if (event.kind == keyboard::KEY_DOWN || event.kind == keyboard::KEY_UP) {
			is_down = event.kind == keyboard::KEY_UP ? 0 : (event.data[0] & keyboard::REPEAT) != 0 ? 2 : 1;
			key = keyboard::key_of(event.data[0]);
			return true;
		}
	}
	return false;
}

} // namespace qos_screen::detail

extern "C" int qos_screen_size(int *const width, int *const height)
{
	display::Info info{};
	if (!display::info(info)) {
		return 0;
	}
	*width = static_cast<int>(info.width);
	*height = static_cast<int>(info.height);
	return 1;
}

extern "C" int qos_screen_put(const size_t offset, const void *const pixels, const size_t length)
{
	const auto *bytes = static_cast<const char *>(pixels);
	size_t done = 0;
	while (done < length) {
		const auto written = display::write(static_cast<std::uint32_t>(offset + done),
			std::span<const char>{bytes + done, length - done});
		if (written == display::FAILED || written == 0) {
			return 0;
		}
		done += written;
	}
	display::show();
	return 1;
}

extern "C" int qos_screen_key(const int timeout, int *const is_down, uint32_t *const key)
{
	namespace detail = qos_screen::detail;
	if (!detail::listen()) {
		return 0;
	}
	constexpr int MILLISECONDS_PER_TICK = 10;
	if (detail::next_key(*is_down, *key)) {
		return 1;
	}
	if (timeout == 0) {
		return 0;
	}
	// a tick at least, else 0 would wait for good
	const auto ticks = timeout < 0 ? 0u : static_cast<std::uint32_t>((timeout + MILLISECONDS_PER_TICK - 1) / MILLISECONDS_PER_TICK);
	if (!qos::runtime::Mailbox::wait(ticks)) {
		return 0;
	}
	return detail::next_key(*is_down, *key) ? 1 : 0;
}
