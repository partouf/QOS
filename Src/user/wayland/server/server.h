#pragma once

// The server's state across clients: the globals it offers, the windows on
// the screen and where they are, putting them together, the frame
// callbacks, the keyboard's focus.

#include "seams.h"
#include "wire.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace wayland::server {

class Client;

// What binding a global makes: the object id at version, for client
using BindGlobal = void (*)(Client &client, wire::ObjectId id, std::uint32_t version);

struct Global {
	std::uint32_t name;
	const wire::Interface *interface;
	std::uint32_t version;		// the newest offered
	BindGlobal bind;
};

// Rows [first, end) of something; none if first >= end
struct Rows {
	std::uint32_t first;
	std::uint32_t end;
};

// What a window shows: the pixels its client committed last
struct Content {
	Size size;
	std::vector<Pixel> pixels;	// size.width per row
};

// A toplevel window (xdg_toplevel with its surface, xdg_shell.cpp)
class Window {
public:
	virtual ~Window() = default;
	// The server's wish: this size (0 by 0: the client's choice), focused or not
	virtual void configure(Size size, bool is_focused) = 0;
	// Its pixels; size 0 by 0 if it has none (yet)
	virtual const Content &content() const = 0;
	virtual Client &client() = 0;
	virtual wire::ObjectId surface() const = 0;
};

// A key, as the protocol has it
struct KeyChange {
	std::uint32_t code;		// Linux's (evdev) key code
	bool is_pressed;
	std::uint32_t modifiers;	// XKB's depressed modifier mask (keys.h)
	std::uint32_t locks;	// XKB's locked modifier mask
	std::uint32_t milliseconds;
};

class Server {
public:
	explicit Server(Screen &screen);

	std::span<const Global> globals() const;
	Screen &screen() { return screen_; }
	std::uint32_t next_serial();

	// Windows, placed in the order they came (placement.h)
	void add_window(Window &window);
	void remove_window(Window &window);
	// rows of window's content are new
	void window_changed(Window &window, Rows rows);

	// The client's wl_callback id: done after the next picture
	void add_frame_callback(Client &client, wire::ObjectId callback);

	// The XKB keymap (text with its NUL) sent to every wl_keyboard; none: no keymap
	void set_keymap(std::span<const std::byte> keymap);
	std::span<const std::byte> keymap() const { return keymap_; }

	// A client's wl_keyboard
	void add_keyboard(Client &client, wire::ObjectId keyboard);
	void remove_keyboard(Client &client, wire::ObjectId keyboard);

	// The client goes: nothing of it stays here
	void forget(Client &client);

	// What changed onto the screen, as one picture, then the frame
	// callbacks done with the time
	void compose(std::uint32_t milliseconds);

	// Whether compose() has something to do
	bool has_work() const;

	// The locked modifiers at the start (XKB's mask), before any client
	void set_locks(std::uint32_t locks) { locks_ = locks; }

	// A key to the focused window's client
	void key(const KeyChange &change);

private:
	struct Placed {
		Window *window;
		Rect place;
		Rows changed;	// rows of the place to put again
	};
	struct FrameCallback {
		Client *client;
		wire::ObjectId callback;
	};
	struct Keyboard {
		Client *client;
		wire::ObjectId keyboard;
	};

	void place_all();
	void put(const Placed &placed);
	void fill(Rect rect);
	// configures: the two windows told (else place_all does it)
	void focus(Window *window, bool configures);
	void send_enter(const Keyboard &keyboard, Window &window);

	Screen &screen_;
	std::vector<Placed> windows_;
	std::vector<FrameCallback> frame_callbacks_;
	std::vector<Keyboard> keyboards_;
	std::vector<std::byte> keymap_;
	Window *focused_ = nullptr;
	std::vector<std::uint32_t> pressed_;	// codes held, for enter
	std::uint32_t modifiers_ = 0;
	std::uint32_t locks_ = 0;
	std::uint32_t serial_ = 0;
	bool is_layout_new_ = true;	// everything again, the background too
	bool has_changes_ = false;
};

} // namespace wayland::server
