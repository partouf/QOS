// The USB keyboards' lights (see lights.h)
#include "devices/lights.h"
#include "devices/detail/device.h"
#include "standard.h"

#include "qos/modules/keyboard.h"

#include <cstdint>
#include <vector>

namespace usb::devices::lights::detail {

constexpr std::uint32_t UNKNOWN = 0xFFFFFFFF;

struct Keyboard {
	devices::detail::UsbDevice *device;
	std::uint8_t interface;
	std::uint32_t shown;
	bool has_lights;	// it took every request so far
};

std::vector<Keyboard> *keyboards;	// filled by the module's init, before follow runs

bool send(const Keyboard &keyboard, const std::uint32_t lights)
{
	auto &device = *keyboard.device;
	*reinterpret_cast<volatile std::uint8_t *>(device.buffer) = static_cast<std::uint8_t>(lights);
	return devices::detail::control(device, standard::Setup{standard::TYPE_CLASS | standard::TO_INTERFACE, standard::HID_SET_REPORT,
		standard::HID_OUTPUT_REPORT, keyboard.interface, 1}).has_value();
}

} // namespace usb::devices::lights::detail

namespace usb::devices::lights {

void add(devices::detail::UsbDevice &device, const std::uint8_t interface)
{
	if (detail::keyboards == nullptr) {
		detail::keyboards = new std::vector<detail::Keyboard>{};
	}
	detail::keyboards->push_back(detail::Keyboard{&device, interface, detail::UNKNOWN, true});
}

void follow(std::uintptr_t)
{
	if (detail::keyboards == nullptr) {
		return;
	}
	const auto lights = keyboard::lights();
	for (auto &keyboard : *detail::keyboards) {
		if (keyboard.has_lights && keyboard.shown != lights) {
			keyboard.shown = lights;
			keyboard.has_lights = detail::send(keyboard, lights);
		}
	}
}

} // namespace usb::devices::lights
