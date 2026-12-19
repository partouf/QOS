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

std::uint32_t make_token()
{
	const auto token = system_call(syscall::TOKEN);
	return token != syscall::ERROR ? static_cast<std::uint32_t>(token) : 0;
}

std::uint32_t derive_token(const std::uint32_t token, const syscall::Protection right)
{
	const auto derived = system_call(syscall::TOKEN, token, static_cast<std::uint32_t>(right));
	return token != 0 && derived != syscall::ERROR ? static_cast<std::uint32_t>(derived) : 0;
}

SharedMapping map_shared_pages(const std::uintptr_t address, const std::uint32_t count, const std::uint32_t token)
{
	if (token == 0) {
		return SharedMapping::REFUSED;
	}
	switch (system_call(syscall::MAP_PAGES, address, count, token)) {
	case 0:
		return SharedMapping::MAPPED;
	case syscall::CLAIMED:
		return SharedMapping::CLAIMED;
	default:
		return SharedMapping::REFUSED;
	}
}

} // namespace qos::runtime
