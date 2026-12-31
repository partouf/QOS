// QKernel's module keyboard: keys of other keyboards for the keyboard topic
// (interface qos/modules/keyboard.h, QKernel's side qos/kernel/keyboard.h).
// compile.sh makes its import library Output/libkeyboard.so from QKernel's
// objects.
#include "qos/kernel/keyboard.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/modules/keyboard.h"

#include <cstdint>

void keyboard::key_changed(const std::uint32_t key, const bool released)
{
	qos::keyboard::key_changed(key, released);
}

void keyboard::special_changed(const std::uint32_t key, const bool released)
{
	qos::keyboard::special_changed(key, released);
}

void keyboard::set_lights(const std::uint32_t lights)
{
	qos::keyboard::set_lights(lights);
}

std::uint32_t keyboard::lights()
{
	return qos::keyboard::lights();
}

namespace keyboard::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<keyboard::key_changed>("key_changed", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<keyboard::special_changed>("special_changed", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<keyboard::set_lights>("set_lights", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<keyboard::lights>("lights", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("keyboard"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace keyboard::detail

namespace qos::keyboard {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::keyboard::detail::INFO);
}

} // namespace qos::keyboard
