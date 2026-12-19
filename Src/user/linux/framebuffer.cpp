// /dev/fb0's ioctls (framebuffer.h)
#include "framebuffer.h"

#include "qos/modules/display.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <span>
#include <sys/mman.h>

namespace linux_layer::framebuffer::detail {

constexpr std::uint32_t GET_VARIABLE = 0x4600;	// FBIOGET_VSCREENINFO
constexpr std::uint32_t PUT_VARIABLE = 0x4601;
constexpr std::uint32_t GET_FIXED = 0x4602;	// FBIOGET_FSCREENINFO
constexpr std::uint32_t PAN = 0x4606;		// FBIOPAN_DISPLAY
constexpr std::uint32_t BLANK = 0x4611;

constexpr std::uint32_t PIXEL_BITS = 32;
constexpr std::uint32_t PAGES = 2;	// pictures there is room for, below each other: one shown, one drawn in

// Where a colour is in a pixel (struct fb_bitfield)
struct Bits {
	std::uint32_t offset, length, is_right;
};

// struct fb_var_screeninfo
struct Variable {
	std::uint32_t width, height;
	std::uint32_t virtual_width, virtual_height;
	std::uint32_t x_offset, y_offset;
	std::uint32_t bits_per_pixel, is_grey;
	Bits red, green, blue, alpha;
	std::uint32_t others[20];	// the monitor's timings and the like
};
static_assert(sizeof(Variable) == 160);

// struct fb_fix_screeninfo
struct Fixed {
	char name[16];
	std::uintptr_t memory_address;	// physical: no program's business
	std::uint32_t memory_size;
	std::uint32_t type, type_aux;	// 0: one pixel after the other
	std::uint32_t visual;
	std::uint16_t x_step, y_step, y_wrap;	// how far it can be moved at a time; 0: it can't
	std::uint32_t row_bytes;
	std::uintptr_t registers_address;
	std::uint32_t registers_size;
	std::uint32_t accelerator;
	std::uint16_t capabilities;
	std::uint16_t reserved[2];
};
static_assert(sizeof(Fixed) == (sizeof(std::uintptr_t) == 8 ? 80 : 68));
constexpr std::uint32_t TRUE_COLOUR = 2;

std::uintptr_t mapped = 0;	// 0: it isn't
std::uint32_t mappings;
std::int64_t shown_at;		// nanoseconds
std::uint32_t virtual_height;	// as the program set it; 0: the screen's
std::uint32_t first_row;	// of those, the first on the screen
bool says_when;			// the program moves it (PAN): then that alone shows a picture

std::int64_t now()
{
	timespec time;
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000000000 + time.tv_nsec;
}

// The mapped picture that begins at first_row, onto the screen
void show(const display::Info &info)
{
	const auto row_bytes = info.width * (PIXEL_BITS / 8);
	const std::span<const char> pixels{reinterpret_cast<const char *>(mapped + first_row * row_bytes), info.height * row_bytes};
	for (std::uint32_t at = 0; at < pixels.size();) {
		const auto written = display::write(at, pixels.subspan(at));
		if (written == 0 || written == display::FAILED) {
			return;
		}
		at += written;
	}
	display::show();
}

// Anew: one page, until the program says otherwise
void forget_pages()
{
	virtual_height = 0;
	first_row = 0;
	says_when = false;
}

std::int32_t set_height(const Variable &wanted, const display::Info &info)
{
	if (wanted.virtual_height > PAGES * info.height) {
		return -EINVAL;
	}
	virtual_height = std::max(wanted.virtual_height, info.height);
	first_row = std::min(first_row, virtual_height - info.height);
	return 0;
}

std::int32_t pan(const Variable &wanted, const display::Info &info)
{
	const auto height = std::max(virtual_height, info.height);
	if (wanted.x_offset != 0 || wanted.y_offset > height - info.height) {
		return -EINVAL;
	}
	first_row = wanted.y_offset;
	if (mapped != 0) {
		says_when = true;
		show(info);
	}
	return 0;
}

} // namespace linux_layer::framebuffer::detail

namespace linux_layer::framebuffer {

std::intptr_t map(const std::uintptr_t length)
{
	display::Info info;
	if (!display::info(info)) {
		return -ENODEV;
	}
	const auto size = detail::PAGES * info.width * info.height * (detail::PIXEL_BITS / 8);
	if (length > size) {
		return -EINVAL;
	}
	if (detail::mapped != 0) {
		++detail::mappings;
		return static_cast<std::intptr_t>(detail::mapped);
	}
	void *const memory = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory == MAP_FAILED) {
		return -ENOMEM;
	}
	detail::mapped = reinterpret_cast<std::uintptr_t>(memory);
	detail::mappings = 1;
	detail::shown_at = 0;
	return static_cast<std::intptr_t>(detail::mapped);
}

bool is_kept(const std::uintptr_t address)
{
	if (detail::mapped == 0 || address != detail::mapped) {
		return false;
	}
	if (--detail::mappings != 0) {
		return true;
	}
	detail::mapped = 0;
	detail::forget_pages();
	return false;
}

void forget_all()
{
	detail::mapped = 0;
	detail::forget_pages();
}

void look(const bool is_complete)
{
	constexpr std::int64_t AT_LEAST = 15000000;	// between two, in nanoseconds: at most 66 a second
	constexpr std::int64_t IF_UNSURE = 50000000;
	if (detail::mapped == 0 || detail::says_when) {
		return;
	}
	const auto now = detail::now();
	if (now - detail::shown_at < (is_complete ? AT_LEAST : IF_UNSURE)) {
		return;
	}
	detail::shown_at = now;
	if (display::Info info; display::info(info)) {
		detail::show(info);
	}
}

std::int32_t control(const std::uint32_t request, void *const argument)
{
	look(true);	// ffmpeg asks before every picture: the one before is done
	display::Info info;
	if (!display::info(info)) {
		return -ENODEV;
	}
	switch (request) {
	case detail::GET_VARIABLE: {
		const detail::Variable variable{
			.width = info.width, .height = info.height,
			.virtual_width = info.width, .virtual_height = std::max(detail::virtual_height, info.height),
			.x_offset = 0, .y_offset = detail::first_row,
			.bits_per_pixel = detail::PIXEL_BITS, .is_grey = 0,
			.red = {16, 8, 0}, .green = {8, 8, 0}, .blue = {0, 8, 0}, .alpha = {0, 0, 0},
			.others = {},
		};
		std::memcpy(argument, &variable, sizeof(variable));
		return 0;
	}
	case detail::GET_FIXED: {
		detail::Fixed fixed{};
		std::memcpy(fixed.name, "QOS", 3);
		fixed.row_bytes = info.width * (detail::PIXEL_BITS / 8);
		fixed.memory_size = detail::PAGES * fixed.row_bytes * info.height;
		fixed.y_step = 1;
		fixed.visual = detail::TRUE_COLOUR;
		std::memcpy(argument, &fixed, sizeof(fixed));
		return 0;
	}
	case detail::PUT_VARIABLE:
		return detail::set_height(*static_cast<const detail::Variable *>(argument), info);
	case detail::PAN:
		return detail::pan(*static_cast<const detail::Variable *>(argument), info);
	case detail::BLANK:
		return 0;
	default:
		return -EINVAL;
	}
}

} // namespace linux_layer::framebuffer
