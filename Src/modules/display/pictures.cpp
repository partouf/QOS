#include "pictures.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/channels.h"
#include "qos/modules/display.h"
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <x86gprintrin.h>	// __rdtsc

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>

namespace display::pictures::detail {

constexpr std::uint32_t MOST = 4;	// 1280x768 takes 3.75MB of the kernel's 32MB heap
constexpr std::uint32_t PIXEL = sizeof(std::uint32_t);
constexpr std::uint32_t AT_ONCE = 256 * 1024;	// bytes of one write: interrupts are off meanwhile

// Rows [first, end) of a picture; none: first at or past end
struct Rows {
	std::uint32_t first;
	std::uint32_t end;
};

// No member initialisers: zero, in .bss
struct Picture {
	std::uint32_t program;		// programs::NONE: a free place
	channels::Terminal terminal;
	char *pixels;			// only freed by show_all(), once its program ended
	std::uint32_t width;
	std::uint32_t height;
	std::uint32_t first_changed;	// rows not on the screen yet: [first_changed, end_changed)
	std::uint32_t end_changed;
	Rows hidden_lacks;		// rows the card's hidden picture has an older version of
	bool is_drawn;			// on its way to the screen now
	bool was_shown;
	bool says_when;			// the program calls show()
};

Picture pictures[MOST];
Timings timings;
constinit bool is_vsync_on = true;	// only atomically
constinit qos::SpinLock lock;	// all but the pixels themselves

// lock held
Picture *of_program(const std::uint32_t program)
{
	const auto found = std::ranges::find(pictures, program, &Picture::program);
	return found != std::end(pictures) && program != programs::NONE ? found : nullptr;
}

// The terminal the calling program writes or reads
channels::Terminal callers_terminal()
{
	for (const auto channel : {channels::OUT, channels::ERR, channels::IN}) {
		if (const auto terminal = channels::terminal_of(channel); terminal != channels::NOT_A_TERMINAL) {
			return terminal;
		}
	}
	return channels::NOT_A_TERMINAL;
}

// A black picture for program; false if it can't have one
bool make(const std::uint32_t program)
{
	const auto terminal = callers_terminal();
	channels::PictureSize size;
	if (static_cast<std::uint32_t>(terminal) >= channels::TERMINALS	// none, or one that is never on the screen
		|| !channels::picture_size(std::span<char>{reinterpret_cast<char *>(&size), sizeof(size)})) {
		return false;
	}
	const auto bytes = size.width * size.height * PIXEL;
	auto *const pixels = new (std::nothrow) char[bytes];
	if (pixels == nullptr) {
		return false;
	}
	memset(pixels, 0, bytes);
	{
		const qos::SpinLock::Hold hold{lock};
		const auto free = std::ranges::find(pictures, programs::NONE, &Picture::program);
		const bool is_taken = std::ranges::any_of(pictures, [terminal](const Picture &picture) {
			return picture.program != programs::NONE && picture.terminal == terminal;
		});
		if (free != std::end(pictures) && !is_taken) {
			*free = Picture{program, terminal, pixels, size.width, size.height, 0, size.height, Rows{0, size.height}, false, false, false};
			channels::cover(terminal, true);
			return true;
		}
	}
	delete[] pixels;
	return false;
}

// Taken out of the table, its terminal's text back: its pixels, to be freed
// without the lock (which is held)
char *take_away(Picture &picture)
{
	channels::cover(picture.terminal, false);
	auto *const pixels = picture.pixels;
	picture = Picture{};
	return pixels;
}

Rows both(const Rows one, const Rows other)
{
	return {std::min(one.first, other.first), std::max(one.end, other.end)};
}

using DrawRows = bool (*)(channels::Terminal, std::uint32_t, std::uint32_t, std::uintptr_t, std::uint32_t);

// rows of picture drawn with draw, a strip at a time (interrupts are off for
// each); false if another terminal is on the screen now
bool draw(const Picture &picture, const Rows rows, const DrawRows draw_rows)
{
	constexpr std::uint32_t STRIP = 16;
	const auto pitch = picture.width * PIXEL;
	for (auto row = rows.first; row < rows.end; row += STRIP) {
		if (!draw_rows(picture.terminal, row, std::min(STRIP, rows.end - row),
				reinterpret_cast<std::uintptr_t>(picture.pixels + row * pitch), pitch)) {
			return false;
		}
	}
	return true;
}

// Lock held: what changed, which then counts as being on the screen
Rows take_changed(Picture &picture)
{
	if (!picture.was_shown) {	// something else was there
		picture.first_changed = 0;
		picture.end_changed = picture.height;
	}
	picture.was_shown = true;
	const Rows changed{picture.first_changed, picture.end_changed};
	picture.first_changed = picture.height;
	picture.end_changed = 0;
	return changed;
}

// What changed in picture straight onto the screen, as it is now. Not of a
// program that says when, except when its terminal is back on the screen.
void bring(Picture &picture)
{
	Rows rows;
	const bool is_shown = channels::shown() == picture.terminal;
	{
		const qos::SpinLock::Hold hold{lock};
		if (picture.is_drawn) {
			return;	// by show(): at the next tick
		}
		if (!is_shown) {
			picture.was_shown = false;
			return;
		}
		if (picture.was_shown && picture.says_when) {
			return;
		}
		rows = take_changed(picture);
		picture.hidden_lacks = both(picture.hidden_lacks, rows);
		picture.is_drawn = true;
	}
	const bool is_done = draw(picture, rows, channels::draw_rows);
	const qos::SpinLock::Hold hold{lock};
	picture.was_shown = is_done;
	picture.is_drawn = false;
}

// For the one that is drawn or shown now to be done; whether it was needed.
// No lock held
bool wait_for_turn(const Picture &picture)
{
	constexpr std::uint32_t MOST_MILLISECONDS = 100;	// a frame is 20: something is wrong
	constexpr std::uint32_t REST = 500;			// microseconds
	const auto start = uptime::milliseconds();
	bool has_waited = false;
	while ((__atomic_load_n(&picture.is_drawn, __ATOMIC_ACQUIRE) || channels::is_flipping())
		&& uptime::milliseconds() - start < MOST_MILLISECONDS) {
		has_waited = true;
		uptime::nap(REST);
	}
	return has_waited;
}

// picture, whole as it is now, onto the screen: in the hidden picture, which
// then is the one shown, or, without one, straight
void bring_whole(Picture &picture)
{
	if (channels::shown() != picture.terminal) {
		const qos::SpinLock::Hold hold{lock};
		picture.was_shown = false;
		return;
	}
	const auto before = __rdtsc();
	const bool has_waited = wait_for_turn(picture);
	const bool flips = vsync() && channels::has_hidden();
	Rows rows;
	{
		const qos::SpinLock::Hold hold{lock};
		if (picture.is_drawn) {
			return;	// still: what changed stays noted
		}
		const auto changed = take_changed(picture);
		const auto hidden_lacks = both(picture.hidden_lacks, changed);
		rows = flips ? hidden_lacks : changed;
		picture.hidden_lacks = flips ? changed : hidden_lacks;	// after a flip that is the one shown until now
		picture.is_drawn = true;
	}
	const auto start = __rdtsc();
	const bool is_done = flips
		? draw(picture, rows, channels::draw_hidden) && channels::flip(picture.terminal)
		: draw(picture, rows, channels::draw_rows);
	const auto end = __rdtsc();
	const qos::SpinLock::Hold hold{lock};
	picture.was_shown = is_done;
	picture.is_drawn = false;
	++timings.shown;
	timings.last_rows = rows.first < rows.end ? rows.end - rows.first : 0;
	timings.last_copy = static_cast<std::uint32_t>(end - start);
	timings.longest_copy = std::max(timings.longest_copy, timings.last_copy);
	if (has_waited) {
		++timings.waited;
		timings.longest_wait = std::max(timings.longest_wait, static_cast<std::uint32_t>(start - before));
	}
}

// The boot processor's loop. It alone takes pictures away
void show_all(std::uintptr_t)
{
	for (auto &picture : pictures) {
		if (picture.program == programs::NONE) {
			continue;
		}
		if (programs::family(picture.program) != programs::NONE) {
			bring(picture);
			continue;
		}
		char *pixels;
		{
			const qos::SpinLock::Hold hold{lock};
			pixels = take_away(picture);
		}
		delete[] pixels;
	}
}

} // namespace display::pictures::detail

namespace display::pictures {

bool init()
{
	return uptime::in_background(reinterpret_cast<std::uintptr_t>(&detail::show_all), 0);
}

void show()
{
	detail::Picture *picture;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		picture = detail::of_program(programs::current());
		if (picture == nullptr) {
			return;
		}
		picture->says_when = true;
	}
	detail::bring_whole(*picture);
}

void set_vsync(const bool is_on)
{
	__atomic_store_n(&detail::is_vsync_on, is_on, __ATOMIC_RELEASE);
}

bool vsync()
{
	return __atomic_load_n(&detail::is_vsync_on, __ATOMIC_ACQUIRE);
}

Timings timings()
{
	const qos::SpinLock::Hold hold{detail::lock};
	return detail::timings;
}

std::uint32_t write(const std::uint32_t offset, const std::span<const char> pixels)
{
	const auto program = programs::current();
	if (program == programs::NONE) {
		return FAILED;
	}
	detail::Picture *picture;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		picture = detail::of_program(program);
	}
	if (picture == nullptr) {
		if (!detail::make(program)) {
			return FAILED;
		}
		const qos::SpinLock::Hold hold{detail::lock};
		picture = detail::of_program(program);
	}
	const auto pitch = picture->width * detail::PIXEL;
	const auto size = pitch * picture->height;
	if (offset >= size || pixels.empty()) {
		return 0;
	}
	const auto count = std::min({static_cast<std::uint32_t>(pixels.size()), size - offset, detail::AT_ONCE});
	memcpy(picture->pixels + offset, pixels.data(), count);	// no lock: only this program writes it, and it stays while that runs
	const qos::SpinLock::Hold hold{detail::lock};
	picture->first_changed = std::min(picture->first_changed, offset / pitch);
	picture->end_changed = std::max(picture->end_changed, (offset + count - 1) / pitch + 1);
	return count;
}

} // namespace display::pictures
