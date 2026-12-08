// The temperature sensors thermal knows (sensors.h)
#include "sensors.h"

#include "amd_temperature.h"

#include "qos/memory.h"
#include "qos/text_line.h"
#include "qos/modules/debug.h"
#include "qos/modules/pci.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace thermal::sensors::detail {

namespace amd = qos::thermal::amd;

struct Sensor {
	std::uint32_t slot;	// the node's north bridge: bus 0, this slot, function 3
	std::uint32_t family;
	std::uint32_t node;
};

Sensor found[amd::MAX_NODES];	// zero: .bss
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

} // namespace thermal::sensors::detail

namespace thermal::sensors {

void find()
{
	namespace detail = thermal::sensors::detail;
	namespace amd = qos::thermal::amd;
	if (!detail::is_amd() || detail::cpuid(0).eax < 1) {
		debug::log("thermal: no sensor known on this processor\n");
		return;
	}
	const auto eax = detail::cpuid(1).eax;
	const auto family = amd::family_of(eax);
	if (!amd::is_supported(family, amd::model_of(eax))) {
		debug::log("thermal: no sensor known on this processor\n");
		return;
	}
	for (std::uint32_t node = 0; node < amd::MAX_NODES; ++node) {
		const auto slot = amd::FIRST_NODE_SLOT + node;
		const auto id = pci::read(0, slot, amd::MISC_FUNCTION, 0);
		if (static_cast<std::uint16_t>(id) != amd::PCI_VENDOR) {
			break;	// nodes are numbered without gaps
		}
		detail::found[detail::sensor_count] = detail::Sensor{.slot = slot, .family = family, .node = node};
		detail::log_found(detail::found[detail::sensor_count]);
		++detail::sensor_count;
	}
	if (detail::sensor_count == 0) {
		debug::log("thermal: an AMD processor it knows, but no north bridge at PCI 0:18.3\n");
	}
}

std::uint32_t count()
{
	return detail::sensor_count;
}

std::optional<std::int32_t> millicelsius(const std::uint32_t sensor)
{
	if (sensor >= detail::sensor_count) {
		return std::nullopt;
	}
	return detail::read_millicelsius(detail::found[sensor]);
}

std::uint32_t name(const std::uint32_t sensor, const std::span<char> out)
{
	if (sensor >= detail::sensor_count) {
		return 0;
	}
	qos::TextLine line;
	detail::add_name(line, detail::found[sensor]);
	const auto text = line.view();
	const auto length = std::min(text.size(), out.size());
	memcpy(out.data(), text.data(), length);
	return length;
}

} // namespace thermal::sensors
