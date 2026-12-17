#include "screen.h"
#include "copy_engine.h"
#include "video_memory.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/channels.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <span>

namespace radeon::screen::detail {

namespace display = registers::display;

constexpr std::uint32_t PIXEL = sizeof(std::uint32_t);
constexpr std::uint32_t PICTURES = 2;
constexpr std::uint32_t PICTURE_BYTES = 4 * 1024 * 1024;	// room for each: 1280x768 takes 3.75MB
static_assert(PICTURES * PICTURE_BYTES <= video_memory::MEASURED);

// What is shown, and how it was before. No member initialisers: zero, in .bss
struct State {
	const cards::Found *card;	// nullptr: the text is shown
	std::uint32_t width;
	std::uint32_t height;
	std::uint32_t pitch;		// in pixels
	std::uint32_t shown;		// which picture
	std::uint32_t vga_control;
	std::uint32_t address;
	std::uint32_t address_high;
	std::uintptr_t mapped;		// the pictures for the processor, kept
	const cards::Found *mapped_card;
	bool is_text;			// the terminals are drawn in the one shown
};

State state;
constinit qos::SpinLock lock;	// state, and the display's registers

std::uint64_t picture(const cards::Found &card, const std::uint32_t which)
{
	return video_memory::gpu_address(card) - video_memory::MEASURED + which * PICTURE_BYTES;
}

std::uint32_t hidden() { return 1 - state.shown; }

// A pixel's place in a picture, in bytes
std::uint32_t place(const std::uint32_t x, const std::uint32_t y) { return (y * state.pitch + x) * PIXEL; }

// The controller runs, with a mode these pictures fit
bool has_mode(const registers::Registers &registers)
{
	const auto control = registers.read(display::PICTURE_CONTROL);
	const auto pitch = registers.read(display::PITCH);
	const auto width = registers.read(display::WIDTH);
	const auto height = registers.read(display::HEIGHT);
	return (registers.read(display::CONTROLLER) & display::CONTROLLER_ENABLE) != 0
		&& registers.read(display::PICTURE_ENABLE) == 1
		&& (control & display::DEPTH_BITS) == display::DEPTH_32 && (control & display::FORMAT_BITS) == 0
		&& (control & display::LAYOUT_BITS) == display::LAYOUT_ROWS
		&& width != 0 && height != 0 && width <= pitch && pitch <= PICTURE_BYTES / PIXEL
		&& height <= PICTURE_BYTES / PIXEL / pitch;
}

// QKernel halts: its last line is VGA text. Without the lock, as it may come
// while that is held.
void leave()
{
	if (const auto *const card = state.card; card != nullptr) {
		card->registers.write(display::VGA_CONTROL, state.vga_control);
	}
}

void show(const registers::Registers &registers, const std::uint32_t address, const std::uint32_t high)
{
	registers.write(display::PICTURE_ADDRESS_HIGH, high);	// first: the other one starts the change
	registers.write(display::PICTURE_ADDRESS, address);
	static_cast<void>(registers.read(display::PICTURE_ADDRESS));	// arrived
}

// For channels, which calls them under its own lock: without this one
// (state stays as it is while the terminals are drawn in a picture)
void flip_text()
{
	const auto &card = *state.card;
	video_memory::flush(card);	// what was drawn has arrived before it is shown
	state.shown = hidden();
	const auto now = picture(card, state.shown);
	show(card.registers, static_cast<std::uint32_t>(now), static_cast<std::uint32_t>(now >> 32));
}

bool is_flipping()
{
	return (state.card->registers.read(display::UPDATE) & display::UPDATE_PENDING) != 0;
}

// Until the address set last is the one shown; a frame is 20 ms at most
void wait_until_shown(const registers::Registers &registers)
{
	constexpr std::uint32_t MOST_MILLISECONDS = 100;
	const auto start = uptime::milliseconds();
	while ((registers.read(display::UPDATE) & display::UPDATE_PENDING) != 0
		&& uptime::milliseconds() - start < MOST_MILLISECONDS) {
		asm volatile("pause");	// no rest: another program on this core might want the lock held here
	}
}

} // namespace radeon::screen::detail

namespace radeon::screen {

Result on(const cards::Found &card, Screen &screen)
{
	namespace display = registers::display;
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	auto &state = detail::state;
	if (state.card != nullptr) {
		return Result::BUSY;
	}
	const auto &registers = card.registers;
	if (!detail::has_mode(registers)) {
		return Result::NO_MODE;
	}
	if (video_memory::piece(card) == 0) {
		return Result::NOT_MAPPED;
	}
	if (state.mapped_card != &card) {
		const auto mapped = video_memory::map_below(card, detail::PICTURES * detail::PICTURE_BYTES);
		if (mapped == 0) {
			return Result::NOT_MAPPED;
		}
		state.mapped = mapped;
		state.mapped_card = &card;
	}
	{
		copy_engine::Session session{card};
		if (session.result() != Result::DONE) {
			return session.result();
		}
		session.fill(detail::picture(card, 0), detail::PICTURES * detail::PICTURE_BYTES / detail::PIXEL, 0);
		if (!session.finish()) {
			return Result::NO_ANSWER;
		}
	}
	state.width = registers.read(display::WIDTH);
	state.height = registers.read(display::HEIGHT);
	state.pitch = registers.read(display::PITCH);
	state.vga_control = registers.read(display::VGA_CONTROL);
	state.address = registers.read(display::PICTURE_ADDRESS);
	state.address_high = registers.read(display::PICTURE_ADDRESS_HIGH);
	state.shown = 0;
	state.card = &card;
	const auto first = detail::picture(card, 0);
	detail::show(registers, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(first >> 32));
	registers.write(display::VGA_CONTROL, state.vga_control & ~display::VGA_SHOWN);
	detail::wait_until_shown(registers);
	screen = Screen{state.width, state.height};
	return Result::DONE;
}

Result off(const cards::Found &card)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	auto &state = detail::state;
	if (state.card != &card || state.is_text) {
		return Result::NO_MODE;
	}
	card.registers.write(registers::display::VGA_CONTROL, state.vga_control);
	detail::show(card.registers, state.address, state.address_high);
	state.card = nullptr;
	return Result::DONE;
}

Result text_on(const cards::Found &card)
{
	Screen screen;
	if (const auto result = on(card, screen); result != Result::DONE) {
		return result;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	auto &state = detail::state;
	state.is_text = channels::use_picture(channels::Picture{
		.pixels = state.mapped + state.shown * detail::PICTURE_BYTES,
		.width = state.width,
		.height = state.height,
		.pitch = state.pitch * detail::PIXEL,
		.hidden = state.mapped + detail::hidden() * detail::PICTURE_BYTES,
		.flip = &detail::flip_text,
		.is_flipping = &detail::is_flipping,
		.leave = &detail::leave,
	});
	return state.is_text ? Result::DONE : Result::BUSY;	// then the pictures stay on, empty: screen_off
}

Result text_off(const cards::Found &card)
{
	{
		const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
		if (detail::state.card != &card || !detail::state.is_text) {
			return Result::NO_MODE;
		}
		channels::use_text();
		detail::state.is_text = false;
	}
	return off(card);
}

bool is_on()
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	return detail::state.card != nullptr;
}

Result fill(const cards::Found &card, Area area, const std::uint32_t colour)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	const auto &state = detail::state;
	if (state.card != &card) {
		return Result::NO_MODE;
	}
	if (area.x >= state.width || area.y >= state.height || area.width == 0 || area.height == 0) {
		return Result::DONE;
	}
	area.width = std::min(area.width, state.width - area.x);
	area.height = std::min(area.height, state.height - area.y);
	copy_engine::Session session{card};
	if (session.result() != Result::DONE) {
		return session.result();
	}
	const auto to = detail::picture(card, detail::hidden());
	std::uint32_t commands = 0;
	for (std::uint32_t row = 0; row < area.height; ++row) {
		session.fill(to + detail::place(area.x, area.y + row), area.width, colour);
		if (++commands == copy_engine::MOST_COMMANDS) {
			commands = 0;
			if (!session.finish()) {
				return Result::NO_ANSWER;
			}
		}
	}
	return session.finish() ? Result::DONE : Result::NO_ANSWER;
}

Result copy(const cards::Found &card, const Area from, const std::uint32_t x, const std::uint32_t y)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	const auto &state = detail::state;
	if (state.card != &card) {
		return Result::NO_MODE;
	}
	const auto fits = [&state](const std::uint32_t left, const std::uint32_t top, const Area &area) {
		return area.width <= state.width && left <= state.width - area.width && area.height <= state.height
			&& top <= state.height - area.height;
	};
	if (!fits(from.x, from.y, from) || !fits(x, y, from) || from.width == 0) {
		return Result::OUTSIDE;
	}
	copy_engine::Session session{card};
	if (session.result() != Result::DONE) {
		return session.result();
	}
	const auto to_picture = detail::picture(card, detail::hidden());
	const auto from_picture = detail::picture(card, state.shown);
	std::uint32_t commands = 0;
	for (std::uint32_t row = 0; row < from.height; ++row) {
		session.copy(to_picture + detail::place(x, y + row), from_picture + detail::place(from.x, from.y + row), from.width);
		if (++commands == copy_engine::MOST_COMMANDS) {
			commands = 0;
			if (!session.finish()) {
				return Result::NO_ANSWER;
			}
		}
	}
	return session.finish() ? Result::DONE : Result::NO_ANSWER;
}

Result put(const cards::Found &card, const std::uint32_t x, const std::uint32_t y, const std::uint32_t width,
	const std::span<const char> pixels)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	const auto &state = detail::state;
	if (state.card != &card) {
		return Result::NO_MODE;
	}
	if (width == 0 || width > state.width || x > state.width - width || pixels.size() % (width * detail::PIXEL) != 0) {
		return Result::OUTSIDE;
	}
	const auto bytes = width * detail::PIXEL;
	const auto height = pixels.size() / bytes;
	if (height > state.height || y > state.height - height) {
		return Result::OUTSIDE;
	}
	const auto to = state.mapped + detail::hidden() * detail::PICTURE_BYTES;
	for (std::uint32_t row = 0; row < height; ++row) {
		memcpy(reinterpret_cast<void *>(to + detail::place(x, y + row)), pixels.data() + row * bytes, bytes);
	}
	video_memory::flush(card);
	return Result::DONE;
}

Result flip(const cards::Found &card)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{detail::lock};
	auto &state = detail::state;
	if (state.card != &card || state.is_text) {
		return Result::NO_MODE;
	}
	state.shown = detail::hidden();
	const auto now = detail::picture(card, state.shown);
	detail::show(card.registers, static_cast<std::uint32_t>(now), static_cast<std::uint32_t>(now >> 32));
	detail::wait_until_shown(card.registers);
	return Result::DONE;
}

} // namespace radeon::screen
