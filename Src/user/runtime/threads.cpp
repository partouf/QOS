// Starting a thread with C++'s types (qos/runtime/threads.h)
#include "qos/runtime/threads.h"

#include "qos/modules/threads.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"

#include <cstdint>
#include <optional>

namespace qos::runtime::threads::detail {

constexpr std::uintptr_t STACK_ALIGNMENT = 16;	// threads::start's

} // namespace qos::runtime::threads::detail

namespace qos::runtime::threads {

std::optional<std::uint32_t> start(const Entry entry, void *const argument, const std::uintptr_t stack_top,
	const std::uintptr_t thread_pointer, const Placement &placement)
{
	const auto id = ::threads::start(reinterpret_cast<std::uintptr_t>(entry), argument, stack_top, thread_pointer,
		static_cast<std::uint32_t>(placement.work), static_cast<std::uint32_t>(placement.shared_memory),
		static_cast<std::uint32_t>(placement.if_unmet));
	return id != ::threads::FAILED ? std::optional<std::uint32_t>{id} : std::nullopt;
}

std::optional<std::uint32_t> start(const Entry entry, void *const argument, const thread_storage::Block &block,
	const Placement &placement)
{
	return start(entry, argument, block.low / detail::STACK_ALIGNMENT * detail::STACK_ALIGNMENT, block.thread_pointer,
		placement);
}

void exit_thread(const std::uint32_t exit_value)
{
	system_call(syscall::EXIT_THREAD, exit_value);
	__builtin_unreachable();
}

} // namespace qos::runtime::threads
