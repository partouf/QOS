// The server's state across clients (server.h)

#include "server.h"

#include "client.h"
#include "objects.h"
#include "placement.h"
#include "protocol.h"

#include <algorithm>
#include <iterator>

namespace wayland::server::detail {

namespace protocol = wayland::protocol;

constexpr Pixel BACKGROUND = 0x00203040;

// The versions are what the server implements, not the newest the XML knows
constexpr Global GLOBALS[] = {
	{1, &protocol::wl_compositor::interface, 6, &bind_compositor},
	{2, &protocol::wl_shm::interface, 1, &bind_shm},
	{3, &protocol::xdg_wm_base::interface, 5, &bind_wm_base},
	{4, &protocol::wl_output::interface, 4, &bind_output},
	{5, &protocol::wl_seat::interface, 7, &bind_seat},
};

Rows both(const Rows one, const Rows other)
{
	if (one.first >= one.end) {
		return other;
	}
	if (other.first >= other.end) {
		return one;
	}
	return {std::min(one.first, other.first), std::max(one.end, other.end)};
}

} // namespace wayland::server::detail

namespace wayland::server {

Server::Server(Screen &screen) : screen_{screen} {}

std::span<const Global> Server::globals() const
{
	return detail::GLOBALS;
}

std::uint32_t Server::next_serial()
{
	return ++serial_;
}

void Server::add_window(Window &window)
{
	windows_.push_back(Placed{.window = &window, .place = {}, .changed = {}});
	focus(&window, false);
	place_all();
}

void Server::remove_window(Window &window)
{
	std::erase_if(windows_, [&window](const Placed &placed) { return placed.window == &window; });
	if (focused_ == &window) {
		focused_ = nullptr;
		focus(windows_.empty() ? nullptr : windows_.back().window, false);
	}
	place_all();
}

void Server::window_changed(Window &window, const Rows rows)
{
	const auto found = std::ranges::find(windows_, &window, &Placed::window);
	if (found == windows_.end()) {
		return;
	}
	found->changed = detail::both(found->changed, {std::min(rows.first, found->place.height), std::min(rows.end, found->place.height)});
	has_changes_ = true;
}

void Server::add_frame_callback(Client &client, const wire::ObjectId callback)
{
	frame_callbacks_.push_back(FrameCallback{.client = &client, .callback = callback});
}

void Server::set_keymap(const std::span<const std::byte> keymap)
{
	keymap_.assign(keymap.begin(), keymap.end());
}

void Server::add_keyboard(Client &client, const wire::ObjectId keyboard)
{
	keyboards_.push_back(Keyboard{.client = &client, .keyboard = keyboard});
	if (focused_ != nullptr && &focused_->client() == &client) {
		send_enter(keyboards_.back(), *focused_);
	}
}

void Server::remove_keyboard(Client &client, const wire::ObjectId keyboard)
{
	std::erase_if(keyboards_, [&client, keyboard](const Keyboard &one) { return one.client == &client && one.keyboard == keyboard; });
}

void Server::forget(Client &client)
{
	std::erase_if(frame_callbacks_, [&client](const FrameCallback &one) { return one.client == &client; });
	std::erase_if(keyboards_, [&client](const Keyboard &one) { return one.client == &client; });
}

void Server::compose(const std::uint32_t milliseconds)
{
	if (is_layout_new_) {
		fill(Rect{.x = 0, .y = 0, .width = screen_.size().width, .height = screen_.size().height});
		for (auto &placed : windows_) {
			placed.changed = {0, placed.place.height};
		}
		is_layout_new_ = false;
		has_changes_ = true;
	}
	if (has_changes_) {
		for (auto &placed : windows_) {
			put(placed);
			placed.changed = {};
		}
		screen_.present();
		has_changes_ = false;
	}
	auto callbacks = std::move(frame_callbacks_);
	frame_callbacks_.clear();
	for (const auto &[client, callback] : callbacks) {
		if (!protocol::wl_callback::events::done(client->output(), callback, milliseconds)) {
			client->lost_event();
		}
		client->remove(callback);
	}
}

bool Server::has_work() const
{
	return is_layout_new_ || has_changes_ || !frame_callbacks_.empty();
}

void Server::key(const KeyChange &change)
{
	if (change.is_pressed) {
		if (std::ranges::find(pressed_, change.code) != pressed_.end()) {
			return;	// QOS's own repeat: the clients repeat themselves (wl_keyboard.repeat_info)
		}
		pressed_.push_back(change.code);
	} else {
		std::erase(pressed_, change.code);
	}
	if (focused_ == nullptr) {
		modifiers_ = change.modifiers;
		locks_ = change.locks;
		return;
	}
	const auto serial = next_serial();
	const auto state = change.is_pressed ? protocol::wl_keyboard::KeyState::PRESSED : protocol::wl_keyboard::KeyState::RELEASED;
	for (const auto &[client, keyboard] : keyboards_) {
		if (client != &focused_->client()) {
			continue;
		}
		bool is_written = protocol::wl_keyboard::events::key(client->output(), keyboard, serial, change.milliseconds, change.code, state);
		if (change.modifiers != modifiers_ || change.locks != locks_) {
			is_written = is_written
				&& protocol::wl_keyboard::events::modifiers(client->output(), keyboard, serial, change.modifiers, 0, change.locks, 0);
		}
		if (!is_written) {
			client->lost_event();
		}
	}
	modifiers_ = change.modifiers;
	locks_ = change.locks;
}

void Server::place_all()
{
	const auto places = placement::side_by_side(screen_.size(), windows_.size());
	for (std::size_t i = 0; i < windows_.size(); ++i) {
		windows_[i].place = places[i];
		windows_[i].window->configure(Size{places[i].width, places[i].height}, windows_[i].window == focused_);
	}
	is_layout_new_ = true;
}

// The changed rows of a window: its content, the rest of its place background
void Server::put(const Placed &placed)
{
	const auto &content = placed.window->content();
	std::vector<Pixel> row(placed.place.width);
	for (auto y = placed.changed.first; y < placed.changed.end && y < placed.place.height; ++y) {
		std::ranges::fill(row, detail::BACKGROUND);
		if (y < content.size.height) {
			const auto width = std::min(content.size.width, placed.place.width);
			const auto *const from = content.pixels.data() + static_cast<std::size_t>(y) * content.size.width;
			std::copy(from, from + width, row.begin());
		}
		screen_.put_row(placed.place.x, placed.place.y + y, row);
	}
}

void Server::fill(const Rect rect)
{
	const std::vector<Pixel> row(rect.width, detail::BACKGROUND);
	for (auto y = rect.y; y < rect.y + rect.height; ++y) {
		screen_.put_row(rect.x, y, row);
	}
}

void Server::focus(Window *const window, const bool configures)
{
	if (focused_ == window) {
		return;
	}
	if (focused_ != nullptr) {
		const auto serial = next_serial();
		for (const auto &[client, keyboard] : keyboards_) {
			if (client == &focused_->client() && !protocol::wl_keyboard::events::leave(client->output(), keyboard, serial, focused_->surface())) {
				client->lost_event();
			}
		}
	}
	auto *const before = focused_;
	focused_ = window;
	for (const auto &placed : windows_) {
		if (configures && (placed.window == before || placed.window == window)) {
			placed.window->configure(Size{placed.place.width, placed.place.height}, placed.window == window);
		}
	}
	if (window == nullptr) {
		return;
	}
	for (const auto &keyboard : keyboards_) {
		if (keyboard.client == &window->client()) {
			send_enter(keyboard, *window);
		}
	}
}

void Server::send_enter(const Keyboard &keyboard, Window &window)
{
	const auto serial = next_serial();
	const auto keys = std::as_bytes(std::span{pressed_});
	if (!protocol::wl_keyboard::events::enter(keyboard.client->output(), keyboard.keyboard, serial, window.surface(), keys)
		|| !protocol::wl_keyboard::events::modifiers(keyboard.client->output(), keyboard.keyboard, next_serial(), modifiers_, 0, locks_, 0)) {
		keyboard.client->lost_event();
	}
}

} // namespace wayland::server
