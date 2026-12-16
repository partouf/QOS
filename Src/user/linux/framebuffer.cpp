// /dev/fb0's ioctls (framebuffer.h)
#include "framebuffer.h"

#include "qos/modules/display.h"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <span>
#include <sys/mman.h>

namespace linux_layer::framebuffer::detail {

constexpr std::uint32_t GET_VARIABLE = 0x4600;	// FBIOGET_VSCREENINFO
constexpr std::uint32_t PUT_VARIABLE = 0x4601;
constexpr std::uint32_t GET_FIXED = 0x4602;	// FBIOGET_FSCREENINFO
constexpr std::uint32_t BLANK = 0x4611;

constexpr std::uint32_t PIXEL_BITS = 32;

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
	std::uint32_t memory_address;	// physical: no program's business
	std::uint32_t memory_size;
	std::uint32_t type, type_aux;	// 0: one pixel after the other
	std::uint32_t visual;
	std::uint16_t x_step, y_step, y_wrap;
	std::uint32_t row_bytes;
	std::uint32_t registers_address, registers_size;
	std::uint32_t accelerator;
	std::uint16_t capabilities;
	std::uint16_t reserved[2];
};
static_assert(sizeof(Fixed) == 68);
constexpr std::uint32_t TRUE_COLOUR = 2;

std::uintptr_t mapped = 0;	// 0: it isn't
std::uint32_t mapped_size;
std::uint32_t mappings;
std::int64_t shown_at;		// nanoseconds

std::int64_t now()
{
	timespec time;
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000000000 + time.tv_nsec;
}

} // namespace linux_layer::framebuffer::detail

namespace linux_layer::framebuffer {

std::int32_t map(const std::uint32_t length)
{
	display::Info info;
	if (!display::info(info)) {
		return -ENODEV;
	}
	const auto size = info.width * info.height * (detail::PIXEL_BITS / 8);
	if (length > size) {
		return -EINVAL;
	}
	if (detail::mapped != 0) {
		++detail::mappings;
		return static_cast<std::int32_t>(detail::mapped);
	}
	void *const memory = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory == MAP_FAILED) {
		return -ENOMEM;
	}
	detail::mapped = reinterpret_cast<std::uintptr_t>(memory);
	detail::mapped_size = size;
	detail::mappings = 1;
	detail::shown_at = 0;
	return static_cast<std::int32_t>(detail::mapped);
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
	return false;
}

void forget_all()
{
	detail::mapped = 0;
}

void look(const bool is_complete)
{
	constexpr std::int64_t AT_LEAST = 15000000;	// between two, in nanoseconds: at most 66 a second
	constexpr std::int64_t IF_UNSURE = 50000000;
	if (detail::mapped == 0) {
		return;
	}
	const auto now = detail::now();
	if (now - detail::shown_at < (is_complete ? AT_LEAST : IF_UNSURE)) {
		return;
	}
	detail::shown_at = now;
	const std::span<const char> pixels{reinterpret_cast<const char *>(detail::mapped), detail::mapped_size};
	for (std::uint32_t at = 0; at < pixels.size();) {
		const auto written = display::write(at, pixels.subspan(at));
		if (written == 0 || written == display::FAILED) {
			return;
		}
		at += written;
	}
	display::show();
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
			.virtual_width = info.width, .virtual_height = info.height,
			.x_offset = 0, .y_offset = 0,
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
		fixed.memory_size = fixed.row_bytes * info.height;
		fixed.visual = detail::TRUE_COLOUR;
		std::memcpy(argument, &fixed, sizeof(fixed));
		return 0;
	}
	case detail::PUT_VARIABLE:
	case detail::BLANK:
		return 0;
	default:
		return -EINVAL;
	}
}

} // namespace linux_layer::framebuffer
