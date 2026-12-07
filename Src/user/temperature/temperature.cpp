// temperature: the temperature of every sensor the module thermal knows,
// a line each ("AMD family 14h node 0: 61.5 C"). "temperature SECONDS" again
// every second for that long (watching a machine warm up). Exits with 0,
// or 1 without a sensor.
#include "qos/modules/thermal.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <time.h>

namespace temperature::detail {

void print_all()
{
	for (std::uint32_t sensor = 0; sensor < thermal::count(); ++sensor) {
		char name[48];
		const auto length = thermal::name(sensor, name);
		const auto mc = thermal::millicelsius(sensor);
		qos::runtime::println("{}: {}.{} C", std::string_view{name, length}, mc / 1000, (mc < 0 ? -mc : mc) % 1000 / 100);
	}
}

} // namespace temperature::detail

int main()
{
	namespace detail = temperature::detail;
	if (thermal::count() == 0) {
		qos::runtime::println("temperature: no sensor known on this machine");
		return 1;
	}
	std::uint32_t seconds = 0;
	const auto first = qos::runtime::arguments()[0];	// "" without arguments
	std::from_chars(first.data(), first.data() + first.size(), seconds);
	detail::print_all();
	for (std::uint32_t i = 0; i < seconds; ++i) {
		const timespec second{.tv_sec = 1, .tv_nsec = 0};
		nanosleep(&second, nullptr);
		detail::print_all();
	}
	return 0;
}
