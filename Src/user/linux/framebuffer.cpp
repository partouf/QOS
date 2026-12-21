// /dev/fb0's and /dev/fb1's ioctls and mappings (framebuffer.h)
#include "framebuffer.h"

#include "qos/modules/display.h"
#include "qos/modules/g19.h"

#include <algorithm>
#include <cstddef>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <optional>
#include <span>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace linux_layer::framebuffer::detail {

constexpr std::uint32_t GET_VARIABLE = 0x4600;	// FBIOGET_VSCREENINFO
constexpr std::uint32_t PUT_VARIABLE = 0x4601;
constexpr std::uint32_t GET_FIXED = 0x4602;	// FBIOGET_FSCREENINFO
constexpr std::uint32_t PAN = 0x4606;		// FBIOPAN_DISPLAY
constexpr std::uint32_t BLANK = 0x4611;

constexpr std::uint32_t PAGES = 2;	// pictures there is room for, below each other: one shown, one drawn in
constexpr std::size_t SCREENS = 2;
constexpr std::string_view PATHS[SCREENS] = {"/dev/fb0", "/dev/fb1"};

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

// What a screen is: its size and how a pixel is made up
struct Layout {
	std::uint32_t width, height;
	std::uint32_t pixel_bits;
	Bits red, green, blue;

	std::uint32_t row_bytes() const { return width * (pixel_bits / 8); }
};

// A screen's mapping by the program
struct Mapping {
	std::uintptr_t address;	// 0: it isn't
	std::uint32_t count;
	std::int64_t shown_at;	// nanoseconds
	std::uint32_t virtual_height;	// as the program set it; 0: the screen's
	std::uint32_t first_row;	// of those, the first on the screen
	bool says_when;		// the program moves it (PAN): then that alone shows a picture
	bool was_complete;	// the last one shown was taken as the program rested
};

Mapping mappings[SCREENS];

Mapping &mapping_of(const Screen screen)
{
	return mappings[static_cast<std::size_t>(screen)];
}

std::optional<Layout> layout_of(const Screen screen)
{
	if (screen == Screen::G19) {
		return Layout{g19::WIDTH, g19::HEIGHT, 16, {11, 5, 0}, {5, 6, 0}, {0, 5, 0}};
	}
	display::Info info;
	if (!display::info(info)) {
		return std::nullopt;
	}
	return Layout{info.width, info.height, 32, {16, 8, 0}, {8, 8, 0}, {0, 8, 0}};
}

std::int64_t now()
{
	timespec time;
	clock_gettime(CLOCK_MONOTONIC, &time);
	return std::int64_t{time.tv_sec} * 1000000000 + time.tv_nsec;
}

// pixels, a whole picture, onto the display
void show_on_display(const std::span<const char> pixels)
{
	for (std::uint32_t at = 0; at < pixels.size();) {
		const auto written = display::write(at, pixels.subspan(at));
		if (written == 0 || written == display::FAILED) {
			return;
		}
		at += written;
	}
	display::show();
}

// pixels, a whole picture, onto the G19: its device file, which sends one
// at every write
void show_on_g19(const std::span<const char> pixels)
{
	const int descriptor = open(PATHS[static_cast<std::size_t>(Screen::G19)].data(), O_WRONLY);
	if (descriptor < 0) {
		return;
	}
	pwrite(descriptor, pixels.data(), pixels.size(), 0);
	close(descriptor);
}

// The mapped picture that begins at first_row, onto its screen
void show(const Screen screen, const Layout &layout)
{
	const auto &mapping = mapping_of(screen);
	const auto row_bytes = layout.row_bytes();
	const std::span<const char> pixels{reinterpret_cast<const char *>(mapping.address + mapping.first_row * row_bytes),
		layout.height * row_bytes};
	if (screen == Screen::G19) {
		show_on_g19(pixels);
	} else {
		show_on_display(pixels);
	}
}

// Anew: one page, until the program says otherwise
void forget_pages(Mapping &mapping)
{
	mapping.virtual_height = 0;
	mapping.first_row = 0;
	mapping.says_when = false;
}

std::int32_t set_height(Mapping &mapping, const Variable &wanted, const Layout &layout)
{
	if (wanted.virtual_height > PAGES * layout.height) {
		return -EINVAL;
	}
	mapping.virtual_height = std::max(wanted.virtual_height, layout.height);
	mapping.first_row = std::min(mapping.first_row, mapping.virtual_height - layout.height);
	return 0;
}

std::int32_t pan(const Screen screen, const Variable &wanted, const Layout &layout)
{
	auto &mapping = mapping_of(screen);
	const auto height = std::max(mapping.virtual_height, layout.height);
	if (wanted.x_offset != 0 || wanted.y_offset > height - layout.height) {
		return -EINVAL;
	}
	mapping.first_row = wanted.y_offset;
	if (mapping.address != 0) {
		mapping.says_when = true;
		show(screen, layout);
	}
	return 0;
}

} // namespace linux_layer::framebuffer::detail

namespace linux_layer::framebuffer {

std::optional<Screen> screen_of(const std::string_view path)
{
	for (std::size_t i = 0; i < detail::SCREENS; ++i) {
		if (path == detail::PATHS[i]) {
			return static_cast<Screen>(i);
		}
	}
	return std::nullopt;
}

void written(const Screen screen)
{
	if (screen == Screen::DISPLAY) {
		display::show();	// such programs write a whole picture at once
	}
}

std::intptr_t map(const Screen screen, const std::uintptr_t length)
{
	const auto layout = detail::layout_of(screen);
	if (!layout) {
		return -ENODEV;
	}
	const auto size = detail::PAGES * layout->row_bytes() * layout->height;
	if (length > size) {
		return -EINVAL;
	}
	auto &mapping = detail::mapping_of(screen);
	if (mapping.address != 0) {
		++mapping.count;
		return static_cast<std::intptr_t>(mapping.address);
	}
	void *const memory = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory == MAP_FAILED) {
		return -ENOMEM;
	}
	mapping.address = reinterpret_cast<std::uintptr_t>(memory);
	mapping.count = 1;
	mapping.shown_at = 0;
	return static_cast<std::intptr_t>(mapping.address);
}

bool is_kept(const std::uintptr_t address)
{
	for (auto &mapping : detail::mappings) {
		if (mapping.address == 0 || address != mapping.address) {
			continue;
		}
		if (--mapping.count != 0) {
			return true;
		}
		mapping.address = 0;
		detail::forget_pages(mapping);
		return false;
	}
	return false;
}

void forget_all()
{
	for (auto &mapping : detail::mappings) {
		mapping.address = 0;
		detail::forget_pages(mapping);
	}
}

void look(const Rest rest)
{
	constexpr std::int64_t IF_UNSURE = 50000000;	// nanoseconds
	for (std::size_t i = 0; i < detail::SCREENS; ++i) {
		auto &mapping = detail::mappings[i];
		if (mapping.address == 0 || mapping.says_when) {
			continue;
		}
		// a short rest after one taken while it drew at once too: links2 reads
		// a key (one taken), waits for nothing (libevent), draws, then rests long
		const auto now = detail::now();
		const bool is_complete = rest != Rest::NONE;
		const bool is_due = rest == Rest::LONG || (is_complete && !mapping.was_complete);
		if (!is_due && now - mapping.shown_at < (is_complete ? LONG_REST : IF_UNSURE)) {
			continue;
		}
		mapping.shown_at = now;
		mapping.was_complete = is_complete;
		const auto screen = static_cast<Screen>(i);
		if (const auto layout = detail::layout_of(screen)) {
			detail::show(screen, *layout);
		}
	}
}

std::int32_t control(const Screen screen, const std::uint32_t request, void *const argument)
{
	look(Rest::SHORT);	// ffmpeg asks before every picture: the one before is done
	const auto layout = detail::layout_of(screen);
	if (!layout) {
		return -ENODEV;
	}
	auto &mapping = detail::mapping_of(screen);
	switch (request) {
	case detail::GET_VARIABLE: {
		const detail::Variable variable{
			.width = layout->width, .height = layout->height,
			.virtual_width = layout->width, .virtual_height = std::max(mapping.virtual_height, layout->height),
			.x_offset = 0, .y_offset = mapping.first_row,
			.bits_per_pixel = layout->pixel_bits, .is_grey = 0,
			.red = layout->red, .green = layout->green, .blue = layout->blue, .alpha = {0, 0, 0},
			.others = {},
		};
		std::memcpy(argument, &variable, sizeof(variable));
		return 0;
	}
	case detail::GET_FIXED: {
		detail::Fixed fixed{};
		std::memcpy(fixed.name, "QOS", 3);
		fixed.row_bytes = layout->row_bytes();
		fixed.memory_size = detail::PAGES * fixed.row_bytes * layout->height;
		fixed.y_step = 1;
		fixed.visual = detail::TRUE_COLOUR;
		std::memcpy(argument, &fixed, sizeof(fixed));
		return 0;
	}
	case detail::PUT_VARIABLE:
		return detail::set_height(mapping, *static_cast<const detail::Variable *>(argument), *layout);
	case detail::PAN:
		return detail::pan(screen, *static_cast<const detail::Variable *>(argument), *layout);
	case detail::BLANK:
		return 0;
	default:
		return -EINVAL;
	}
}

} // namespace linux_layer::framebuffer
