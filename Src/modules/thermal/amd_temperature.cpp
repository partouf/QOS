// The temperature AMD families 10h-16h report (see amd_temperature.h)
#include "amd_temperature.h"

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
	switch (family) {
	case 0x10:	// Phenom, Athlon II, Opteron
	case 0x11:	// Turion (Griffin)
	case 0x12:	// Llano
	case 0x14:	// Bobcat: E-350, C-50, ...
	case 0x16:	// Jaguar, Puma: Kabini, Beema
		return true;
	case 0x15:	// Bulldozer to Excavator: not 60h-7Fh (Carrizo, Bristol Ridge)
		return model < 0x60;
	default:
		return false;
	}
}

std::int32_t millicelsius_from(const std::uint32_t reported)
{
	return static_cast<std::int32_t>(reported >> 21) * 125;	// 11 bits of 1/8 degree: 0 to 255.875 C
}

} // namespace qos::thermal::amd
