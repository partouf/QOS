// The G19's LCD (see panel.h). The frame format and the brightness request
// are those of the drivers lg4l and libg19 (Docs/Usb.md, part 2).
#include "panel.h"

#include "qos/modules/g19.h"
#include "qos/modules/usb.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace g19::panel::detail {

constexpr std::uint8_t FRAME_ENDPOINT = 0x02;
constexpr std::uint32_t PIXELS = WIDTH * HEIGHT;
constexpr std::uint32_t PICTURE_BYTES = PIXELS * sizeof(std::uint16_t);
constexpr std::uint32_t HEADER_BYTES = 512;
constexpr std::uint8_t HEADER_START[] = {0x10, 0x0F, 0x00, 0x58, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0x01, 0xEF, 0x00, 0x0F};

constexpr std::uint8_t TO_INTERFACE_VENDOR = 0x41;
constexpr std::uint8_t SET_BRIGHTNESS = 0x0A;
constexpr std::uint8_t BRIGHTNESS_REST[] = {0xE2, 0x12, 0x00, 0x8C, 0x11, 0x00, 0x10, 0x00};	// after the level, as lg4l sends it

usb::Claimed lcd;
std::uint16_t *picture;	// row after row
std::uint16_t *frame;	// the header, then column after column

void fill_header()
{
	auto *header = reinterpret_cast<std::uint8_t *>(frame);
	for (std::uint32_t i = 0; i < HEADER_BYTES; ++i) {
		header[i] = static_cast<std::uint8_t>(i);
	}
	memcpy(header, HEADER_START, sizeof(HEADER_START));
}

// The panel is portrait inside: its pixel p is x = p / HEIGHT, y = p % HEIGHT
void transpose()
{
	auto *pixels = frame + HEADER_BYTES / sizeof(std::uint16_t);
	for (std::uint32_t x = 0; x < WIDTH; ++x) {
		for (std::uint32_t y = 0; y < HEIGHT; ++y) {
			*pixels++ = picture[y * WIDTH + x];
		}
	}
}

} // namespace g19::panel::detail

namespace g19::panel {

bool start(const usb::Claimed device)
{
	detail::picture = new std::uint16_t[detail::PIXELS]{};
	detail::frame = new std::uint16_t[(detail::HEADER_BYTES + detail::PICTURE_BYTES) / sizeof(std::uint16_t)];
	detail::lcd = device;
	detail::fill_header();
	return true;
}

std::uint32_t write(const std::uint32_t offset, const std::span<const char> data)
{
	if (offset >= detail::PICTURE_BYTES) {
		return 0;
	}
	const auto taken = static_cast<std::uint32_t>(std::min<std::size_t>(data.size(), detail::PICTURE_BYTES - offset));
	memcpy(reinterpret_cast<char *>(detail::picture) + offset, data.data(), taken);
	detail::transpose();
	const std::span frame{reinterpret_cast<const std::byte *>(detail::frame), detail::HEADER_BYTES + detail::PICTURE_BYTES};
	return usb::bulk_out(detail::lcd, detail::FRAME_ENDPOINT, frame) ? taken : 0;
}

bool set_brightness(const std::uint32_t level)
{
	std::byte request[1 + sizeof(detail::BRIGHTNESS_REST)];
	request[0] = static_cast<std::byte>(std::min<std::uint32_t>(level, 100));
	memcpy(request + 1, detail::BRIGHTNESS_REST, sizeof(detail::BRIGHTNESS_REST));
	return usb::control_out(detail::lcd, detail::TO_INTERFACE_VENDOR, detail::SET_BRIGHTNESS, 0, 0, request);
}

} // namespace g19::panel
