// QKernel's module uptime: the monotonic clock for modules (interface
// qos/modules/uptime.h, QKernel's side qos/kernel/clock.h). compile.sh makes
// its import library Output/libuptime.so from QKernel's objects.
#include "qos/kernel/tasks.h"
#include "qos/kernel/clock.h"
#include "qos/kernel/divide.h"
#include "qos/kernel/tick_functions.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/modules/uptime.h"

#include <cstdint>

std::uint32_t uptime::milliseconds()
{
	constexpr std::uint32_t NANOSECONDS_PER_MILLISECOND = 1000000;
	return static_cast<std::uint32_t>(
		qos::divide::u64_by_u32(static_cast<std::uint64_t>(qos::clock::monotonic()), NANOSECONDS_PER_MILLISECOND));	// no libgcc in QKernel
}

std::uint32_t uptime::utc_seconds()
{
	constexpr std::uint32_t NANOSECONDS_PER_SECOND = 1000000000;
	const auto now = qos::clock::utc();
	if (!qos::clock::has_utc() || now < 0) {
		return 0;
	}
	return static_cast<std::uint32_t>(qos::divide::u64_by_u32(static_cast<std::uint64_t>(now), NANOSECONDS_PER_SECOND));
}

void uptime::nap(const std::uint32_t microseconds)
{
	qos::tasks::rest(microseconds);
}

bool uptime::every_tick(const std::uintptr_t function, const std::uintptr_t argument)
{
	return qos::tick_functions::add(reinterpret_cast<qos::tick_functions::Function>(function), argument);
}

bool uptime::in_background(const std::uintptr_t function, const std::uintptr_t argument)
{
	return qos::tick_functions::add_background(reinterpret_cast<qos::tick_functions::Function>(function), argument);
}

namespace uptime::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<uptime::milliseconds>("milliseconds", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<uptime::nap>("nap", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<uptime::utc_seconds>("utc_seconds", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uintptr_t, std::uintptr_t)>(uptime::every_tick)>("every_tick",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uintptr_t, std::uintptr_t)>(uptime::in_background)>(
		"in_background", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("uptime"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace uptime::detail

namespace qos::clock {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::uptime::detail::INFO);
}

} // namespace qos::clock
