#include "registers.h"

namespace radeon::registers {

std::uint32_t Registers::read(const std::uint32_t offset) const
{
	return *reinterpret_cast<const volatile std::uint32_t *>(mapped + offset);
}

void Registers::write(const std::uint32_t offset, const std::uint32_t value) const
{
	*reinterpret_cast<volatile std::uint32_t *>(mapped + offset) = value;
}

} // namespace radeon::registers
