// The ring 0 module thermal: temperature sensors (interface
// qos/modules/thermal.h). Its init() looks for the ones it knows: on an
// AMD processor of families 10h-16h (amd_temperature.h), one per node,
// found by its north bridge's function 3 on PCI bus 0 (device 0x18 + node,
// through the module pci). The list doesn't change after that, so reading
// it needs no lock; every read of a temperature reads the register anew.
// What it found goes to COM1: "thermal: AMD family 14h node 0, 61.5 C".
#include "amd_temperature.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"
#include "qos/modules/pci.h"
#include "qos/modules/thermal.h"
#include "qos/text_line.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace thermal::detail {

namespace amd = qos::thermal::amd;

struct Sensor {
	std::uint32_t slot;	// the node's north bridge: bus 0, this slot, function 3
	std::uint32_t family;
	std::uint32_t node;
};

Sensor sensors[amd::MAX_NODES];	// zero: .bss
std::uint32_t sensor_count;

struct Cpuid {
	std::uint32_t eax, ebx, ecx, edx;
};

Cpuid cpuid(const std::uint32_t leaf)
{
	Cpuid result{};
	asm volatile("cpuid" : "=a"(result.eax), "=b"(result.ebx), "=c"(result.ecx), "=d"(result.edx) : "a"(leaf), "c"(0));
	return result;
}

// "AuthenticAMD": leaf 0's EBX, EDX, ECX
bool is_amd()
{
	const auto leaf0 = cpuid(0);
	char vendor[12];
	memcpy(vendor, &leaf0.ebx, 4);
	memcpy(vendor + 4, &leaf0.edx, 4);
	memcpy(vendor + 8, &leaf0.ecx, 4);
	return std::string_view{vendor, sizeof(vendor)} == "AuthenticAMD";
}

std::int32_t read_millicelsius(const Sensor &sensor)
{
	return amd::millicelsius_from(pci::read(0, sensor.slot, amd::MISC_FUNCTION, amd::REPORTED_TEMPERATURE));
}

// "AMD family 14h node 0" into line
void add_name(qos::TextLine &line, const Sensor &sensor)
{
	constexpr char DIGITS[] = "0123456789abcdef";
	const char family[2] = {DIGITS[(sensor.family >> 4) & 0xF], DIGITS[sensor.family & 0xF]};
	line.add("AMD family ").add(std::string_view{family, 2}).add("h node ").add_number(sensor.node);
}

// "thermal: AMD family 14h node 0, 61.5 C" on COM1
void log_found(const Sensor &sensor)
{
	const auto mc = read_millicelsius(sensor);	// 0 to 255875: never negative here
	qos::TextLine line;
	line.add("thermal: ");
	add_name(line, sensor);
	line.add(", ").add_number(static_cast<std::uint32_t>(mc) / 1000).add(".");
	line.add_number(static_cast<std::uint32_t>(mc) % 1000 / 100).add(" C\n");
	debug::log(line.view());
}

std::uint32_t init(const qos::module_api::Environment &)
{
	if (!is_amd() || cpuid(0).eax < 1) {
		debug::log("thermal: no sensor known on this processor\n");
		return 0;	// no sensors is a list too
	}
	const auto eax = cpuid(1).eax;
	const auto family = amd::family_of(eax);
	if (!amd::is_supported(family, amd::model_of(eax))) {
		debug::log("thermal: no sensor known on this processor\n");
		return 0;
	}
	for (std::uint32_t node = 0; node < amd::MAX_NODES; ++node) {
		const auto slot = amd::FIRST_NODE_SLOT + node;
		const auto id = pci::read(0, slot, amd::MISC_FUNCTION, 0);
		if (static_cast<std::uint16_t>(id) != amd::PCI_VENDOR) {
			break;	// nodes are numbered without gaps
		}
		sensors[sensor_count] = Sensor{.slot = slot, .family = family, .node = node};
		log_found(sensors[sensor_count]);
		++sensor_count;
	}
	if (sensor_count == 0) {
		debug::log("thermal: an AMD processor it knows, but no north bridge at PCI 0:18.3\n");
	}
	return 0;
}

} // namespace thermal::detail

std::uint32_t thermal::count()
{
	return detail::sensor_count;
}

std::int32_t thermal::millicelsius(const std::uint32_t sensor)
{
	return sensor < detail::sensor_count ? detail::read_millicelsius(detail::sensors[sensor]) : NO_TEMPERATURE;
}

std::uint32_t thermal::name(const std::uint32_t sensor, const std::span<char> out)
{
	if (sensor >= detail::sensor_count) {
		return 0;
	}
	qos::TextLine line;
	detail::add_name(line, detail::sensors[sensor]);
	const auto text = line.view();
	const auto length = text.size() < out.size() ? text.size() : out.size();
	memcpy(out.data(), text.data(), length);
	return static_cast<std::uint32_t>(length);
}

namespace thermal::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<thermal::count>("count"),
	qos::module_api::export_function<thermal::millicelsius>("millicelsius"),
	qos::module_api::export_function<thermal::name>("name"),
};

} // namespace thermal::detail

QOS_MODULE("thermal", thermal::detail::EXPORTS, thermal::detail::init);
