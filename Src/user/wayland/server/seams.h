#pragma once

// What the server core (wayland::server) needs from around it, so that it
// stays plain C++: the daemon (Src/user/wayland/wayland.cpp) gives QOS's,
// the host test its own. The transport isn't here: whoever reads a client's
// connection hands its bytes and handles to Client::receive and sends what
// Client::output holds.

#include "wire.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace wayland::server {

struct Size {
	std::uint32_t width;
	std::uint32_t height;
};

struct Rect {
	std::uint32_t x;
	std::uint32_t y;
	std::uint32_t width;
	std::uint32_t height;
};

// Pixels are 0x00RRGGBB
using Pixel = std::uint32_t;

// Where the windows are put together
class Screen {
public:
	virtual ~Screen() = default;
	virtual Size size() const = 0;
	// How often it shows a new picture, in thousandths of a hertz; 0 if not known
	virtual std::uint32_t refresh_millihertz() const = 0;
	// pixels into row y from column x on (within the screen)
	virtual void put_row(std::uint32_t x, std::uint32_t y, std::span<const Pixel> pixels) = 0;
	// What was put since the last time is a whole picture
	virtual void present() = 0;
};

// The bytes of a client's pool (wl_shm_pool), wherever they are
class PoolMemory {
public:
	virtual ~PoolMemory() = default;
	// false if they aren't all there (past its end, the client gone)
	[[nodiscard]] virtual bool read(std::uint64_t offset, std::span<std::byte> into) = 0;
	// The client made it larger (wl_shm_pool.resize); false if that fails
	[[nodiscard]] virtual bool grow(std::uint32_t size) = 0;
};

// What a client's handles stand for, both ways
class Handles {
public:
	virtual ~Handles() = default;
	// The pool behind a handle from wl_shm.create_pool (the handle is taken,
	// also when it fails); nullptr if there is none
	virtual std::unique_ptr<PoolMemory> open_pool(wire::Handle handle, std::uint32_t size) = 0;
	// A handle that gives the client these bytes (a keymap); nullopt if it can't be made
	virtual std::optional<wire::Handle> share(std::span<const std::byte> bytes) = 0;
	// A handle that came but isn't used after all (a message refused)
	virtual void drop(wire::Handle handle) = 0;
};

} // namespace wayland::server
