// The ring 0 module thermal: temperature sensors (interface
// qos/modules/thermal.h; the sensors: sensors.cpp). This file holds the
// exports.
#include "sensors.h"

#include "qos/modules/thermal.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>

namespace thermal::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	sensors::find();
	return 0;	// no sensors is a list too
}

} // namespace thermal::detail

std::uint32_t thermal::count()
{
	return sensors::count();
}

std::int32_t thermal::millicelsius(const std::uint32_t sensor)
{
	return sensors::millicelsius(sensor).value_or(NO_TEMPERATURE);
}

std::uint32_t thermal::name(const std::uint32_t sensor, const std::span<char> out)
{
	return sensors::name(sensor, out);
}

namespace thermal::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<thermal::count>("count"),
	qos::module_api::export_function<thermal::millicelsius>("millicelsius"),
	qos::module_api::export_function<thermal::name>("name"),
};

} // namespace thermal::detail

QOS_MODULE("thermal", thermal::detail::EXPORTS, thermal::detail::init);
