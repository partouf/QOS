// The temperature AMD families 10h-16h report (see amd_temperature.h)
#include "amd_temperature.h"

#include "qos/abi/hardware.h"

#include <algorithm>

namespace qos::thermal::amd::detail {

constexpr auto AMD = hardware::ProcessorVendor::AMD;
QOS_HARDWARE(DRIVEN) = {
	hardware::processors("temperature of AMD family 10h-12h", AMD, 0x10, 0x12),	// Phenom, Athlon II, Opteron, Turion, Llano
	hardware::processors("temperature of AMD family 14h", AMD, 0x14, 0x14),	// Bobcat: E-350, C-50, ...
	// Bulldozer to Excavator: not 60h-7Fh (Carrizo, Bristol Ridge)
	hardware::processors("temperature of AMD family 15h", AMD, 0x15, 0x15, 0, 0x5F),
	hardware::processors("temperature of AMD family 16h", AMD, 0x16, 0x16),	// Jaguar, Puma: Kabini, Beema
};

} // namespace qos::thermal::amd::detail

namespace qos::thermal::amd {

std::uint32_t family_of(const std::uint32_t cpuid_eax)
{
	const std::uint32_t base = (cpuid_eax >> 8) & 0xF;
	return base == 0xF ? base + ((cpuid_eax >> 20) & 0xFF) : base;
}

std::uint32_t model_of(const std::uint32_t cpuid_eax)
{
	const std::uint32_t base = (cpuid_eax >> 4) & 0xF;
	return ((cpuid_eax >> 8) & 0xF) == 0xF ? base | ((cpuid_eax >> 16) & 0xF) << 4 : base;
}

bool is_supported(const std::uint32_t family, const std::uint32_t model)
{
	const hardware::Processor processor{detail::AMD, static_cast<std::uint16_t>(family), static_cast<std::uint16_t>(model)};
	return std::ranges::any_of(detail::DRIVEN, [&](const hardware::Line &line) { return hardware::is_processor(line, processor); });
}

std::int32_t millicelsius_from(const std::uint32_t reported)
{
	return static_cast<std::int32_t>(reported >> 21) * 125;	// 11 bits of 1/8 degree: 0 to 255.875 C
}

} // namespace qos::thermal::amd
