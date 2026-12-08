// The ring 0 module serial: COM1 (interface: qos/modules/serial.h; the
// UART: uart.cpp). This file holds the exports.
#include "uart.h"

#include "qos/modules/serial.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace serial::detail {

std::uint32_t init(const qos::module_api::Environment &environment)
{
	uart::start(environment.serial_port_lock);
	return 0;	// also without a UART: write() takes nothing
}

} // namespace serial::detail

bool serial::usable()
{
	return uart::is_usable();
}

std::uint32_t serial::write(const std::span<const char> data)
{
	return uart::write(data);
}

namespace serial::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<serial::usable>("usable"),
	qos::module_api::export_function<serial::write>("write"),
};

} // namespace serial::detail

QOS_MODULE("serial", serial::detail::EXPORTS, serial::detail::init);
