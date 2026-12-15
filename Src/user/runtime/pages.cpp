// Pages at an address of the program's choosing (qos/runtime/pages.h)
#include "qos/runtime/pages.h"
#include "qos/runtime/system_call.h"

namespace qos::runtime {

bool map_pages(const std::uintptr_t address, const std::uint32_t count)
{
	return system_call(syscall::MAP_PAGES, address, count) == 0;
}

bool protect_pages(const std::uintptr_t address, const std::uint32_t count, const syscall::Protection protection)
{
	return system_call(syscall::PROTECT_PAGES, address, count, static_cast<std::uint32_t>(protection)) == 0;
}

bool unmap_pages(const std::uintptr_t address, const std::uint32_t count)
{
	return system_call(syscall::UNMAP_PAGES, address, count) == 0;
}

} // namespace qos::runtime
