#include "pictures.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/channels.h"
#include "qos/modules/display.h"
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <span>

namespace display::pictures::detail {

constexpr std::uint32_t MOST = 4;	// 1280x768 takes 3.75MB of the kernel's 32MB heap
constexpr std::uint32_t PIXEL = sizeof(std::uint32_t);
constexpr std::uint32_t AT_ONCE = 256 * 1024;	// bytes of one write: interrupts are off meanwhile

// No member initialisers: zero, in .bss
struct Picture {
	std::uint32_t program;		// programs::NONE: a free place
	channels::Terminal terminal;
	char *pixels;			// only freed by show_all(), once its program ended
	std::uint32_t width;
	std::uint32_t height;
	std::uint32_t first_changed;	// rows not on the screen yet: [first_changed, end_changed)
	std::uint32_t end_changed;
	bool was_shown;
	bool says_when;			// the program calls show()
};

Picture pictures[MOST];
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
	if (terminal == channels::NOT_A_TERMINAL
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
			*free = Picture{program, terminal, pixels, size.width, size.height, 0, size.height, false, false};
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

// What changed in picture onto the screen, a strip at a time; is_whole: the
// program says that it is a whole picture
void bring(Picture &picture, const bool is_whole)
{
	constexpr std::uint32_t STRIP = 16;
	const bool is_shown = channels::shown() == picture.terminal;
	std::uint32_t row;
	std::uint32_t end;
	const std::uint32_t pitch = picture.width * PIXEL;
	{
		const qos::SpinLock::Hold hold{lock};
		if (is_shown && !picture.was_shown) {	// something else was there
			picture.first_changed = 0;
			picture.end_changed = picture.height;
		} else if (picture.says_when && !is_whole) {
			return;
		}
		picture.was_shown = is_shown;
		if (!is_shown) {
			return;
		}
		row = picture.first_changed;
		end = picture.end_changed;
		picture.first_changed = picture.height;
		picture.end_changed = 0;
	}
	for (; row < end; row += STRIP) {
		if (!channels::draw_rows(picture.terminal, row, std::min(STRIP, end - row),
				reinterpret_cast<std::uintptr_t>(picture.pixels + row * pitch), pitch)) {
			picture.was_shown = false;	// another terminal now: all of it when this one is back
			return;
		}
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
			bring(picture, false);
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
	detail::bring(*picture, true);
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
