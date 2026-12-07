// QKernel's module debug: output for testing modules (interface
// qos/modules/debug.h). compile.sh makes its import library
// Output/libdebug.so from QKernel's objects, like libevents.so.
#include "qos/kernel/debug.h"
#include "qos/abi/module_api.h"
#include "qos/modules/debug.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/symbols.h"
#include "qos/vga.h"

#include <string_view>

void debug::print(const std::string_view text)
{
	const qos::screen::Line line;	// whole, also with programs printing on other processors
	vga_print(text);
}

void debug::log(const std::string_view text)
{
	qos::serial_port::write(text);
}

namespace debug::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<debug::print>("print", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<debug::log>("log", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("debug"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace debug::detail

namespace qos::debug {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::debug::detail::INFO);
}

} // namespace qos::debug
