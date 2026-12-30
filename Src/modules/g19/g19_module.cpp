// The ring 0 module g19 (interface qos/modules/g19.h): the G19's LCD as the
// device fb1; the panel itself is panel.cpp's. This file holds the exports
// and init.
#include "keys.h"
#include "panel.h"

#include "qos/abi/hardware.h"
#include "qos/modules/debug.h"
#include "qos/modules/fs.h"
#include "qos/modules/g19.h"
#include "qos/modules/usb.h"
#include "qos/abi/module_api.h"

#include <cstdint>

namespace g19::detail {

constexpr std::uint16_t LOGITECH = 0x046D;
constexpr std::uint16_t G19_LCD = 0xC229;
QOS_HARDWARE(DRIVEN) = {qos::hardware::usb_device("Logitech G19 LCD", LOGITECH, G19_LCD)};

bool is_started;

std::uint32_t write_device(const std::uint32_t offset, const char *data, const std::uint32_t size)
{
	const auto taken = panel::write(offset, {data, size});
	return taken != 0 || size == 0 ? taken : fs::FAILED;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	const auto lcd = usb::claim(LOGITECH, G19_LCD);
	if (lcd == usb::Claimed{0}) {
		return 0;	// no G19 (or no power for its LCD): nothing to do
	}
	is_started = panel::start(lcd) && fs::add_device("fb1", reinterpret_cast<std::uintptr_t>(&write_device));
	debug::print(is_started ? "g19: the LCD is /dev/fb1\n" : "g19: no /dev/fb1\n");
	if (is_started && !keys::start(lcd)) {
		debug::print("g19: no keys\n");
	}
	return 0;
}

} // namespace g19::detail

bool g19::brightness(const std::uint32_t level)
{
	return detail::is_started && panel::set_brightness(level);
}

namespace g19::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<g19::brightness>("brightness"),
};

} // namespace g19::detail

QOS_MODULE("g19", g19::detail::EXPORTS, g19::detail::init);
