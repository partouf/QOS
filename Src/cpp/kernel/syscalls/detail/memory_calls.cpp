// The calls about memory: pages and shared blocks (see calls.h)
#include "calls.h"

#include "qos/abi/syscall.h"
#include "qos/kernel/program.h"
#include "qos/kernel/shared_pages.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::syscall::detail {

// MAP_PAGES: private pages, or a shared block's (a token)
std::uint32_t map_pages_call(const std::uintptr_t address, const std::uint32_t count, const std::uint32_t token)
{
	if (token == 0) {
		return qos::program::map_pages(address, count) ? 0 : qos::syscall::ERROR;
	}
	switch (qos::program::map_shared_pages(address, count, token)) {
	case qos::shared_pages::Mapped::MAPPED:
		return 0;
	case qos::shared_pages::Mapped::CLAIMED:
		return qos::syscall::CLAIMED;
	default:
		return qos::syscall::ERROR;
	}
}

// TOKEN: a new one (0), or one derived from token
std::uint32_t token_call(const std::uint32_t token, const std::uint32_t right)
{
	const auto *program = qos::program::current();
	if (program == nullptr) {
		return qos::syscall::ERROR;
	}
	const auto made = token == 0 ? qos::shared_pages::make_token(program->number)
		: qos::shared_pages::derive_token(program->number, token, static_cast<qos::syscall::Protection>(right));
	return made != qos::shared_pages::NO_TOKEN ? made : qos::syscall::ERROR;
}

} // namespace qos::syscall::detail
