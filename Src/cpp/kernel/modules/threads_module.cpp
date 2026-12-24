// QKernel's module threads: threads in programs (interface
// qos/modules/threads.h, QKernel's side qos/kernel/threads.h,
// Docs/Threads.md). compile.sh makes its import library Output/libthreads.so
// from QKernel's objects.
#include "qos/kernel/threads.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/usermode.h"
#include "qos/abi/module_api.h"
#include "qos/memory.h"
#include "qos/modules/threads.h"

#include <cstdint>
#include <span>

std::uint32_t threads::start(const std::uintptr_t entry, void *const argument, const std::uintptr_t stack_top,
	const std::uintptr_t thread_pointer, const std::uint32_t work, const std::uint32_t shared_memory,
	const std::uint32_t if_unmet)
{
	if (argument == nullptr || work > static_cast<std::uint32_t>(Work::HEAVY)
		|| shared_memory > static_cast<std::uint32_t>(SharedMemory::OFTEN) || if_unmet > static_cast<std::uint32_t>(IfUnmet::FAIL)) {
		return FAILED;
	}
	return qos::threads::start(qos::threads::Request{entry, reinterpret_cast<std::uintptr_t>(argument), stack_top,
		thread_pointer, static_cast<Work>(work), static_cast<SharedMemory>(shared_memory), static_cast<IfUnmet>(if_unmet)});
}

static_assert(threads::MAX_STACK == qos::program::MAX_THREAD_STACK);
static_assert(threads::MAX_STACKS == qos::program::THREAD_STACK_SLOTS);

namespace threads::detail {

// The program's page tables change only on the boot processor
// (qos/kernel/forwarded_calls.h): both calls are carried out there
QOS_CALL std::uint32_t allocate_there(void *size)
{
	return static_cast<std::uint32_t>(qos::program::allocate_thread_stack(*static_cast<const std::uint32_t *>(size)));
}

QOS_CALL std::uint32_t release_there(void *top)
{
	return qos::program::release_thread_stack(*static_cast<const std::uintptr_t *>(top)) ? 1 : 0;
}

} // namespace threads::detail

std::uintptr_t threads::allocate_stack(const std::uint32_t size)
{
	auto copy = size;
	return qos::forwarded_calls::call(threads::detail::allocate_there, &copy);
}

bool threads::release_stack(const std::uintptr_t top)
{
	auto copy = top;
	return qos::forwarded_calls::call(threads::detail::release_there, &copy) != 0;
}

void threads::exit(const std::uint32_t exit_value)
{
	if (qos::usermode::running()) {
		qos::usermode::exit(exit_value);
	}
}

std::uint32_t threads::self()
{
	return qos::threads::current_id();
}

bool threads::join(const std::uint32_t thread, const std::span<char> exit_value)
{
	std::uint32_t value = 0;
	if (exit_value.size() != sizeof(value) || !qos::threads::join(thread, value)) {
		return false;
	}
	memcpy(exit_value.data(), &value, sizeof(value));
	return true;
}

bool threads::try_join(const std::uint32_t thread, const std::span<char> exit_value)
{
	std::uint32_t value = 0;
	if (exit_value.size() != sizeof(value) || !qos::threads::try_join(thread, value)) {
		return false;
	}
	memcpy(exit_value.data(), &value, sizeof(value));
	return true;
}

std::uint32_t threads::wait_while(const std::uintptr_t address, const std::uint32_t expected,
	const std::uint32_t timeout_microseconds)
{
	return static_cast<std::uint32_t>(qos::threads::wait_while(address, expected, timeout_microseconds));
}

std::uint32_t threads::wake_waiting(const std::uintptr_t address, const std::uint32_t count)
{
	return qos::threads::wake_waiting(address, count);
}

bool threads::prepare_wake()
{
	return qos::threads::prepare_wake();
}

std::uint32_t threads::wait_for_wake(const std::uint32_t timeout_microseconds)
{
	return static_cast<std::uint32_t>(qos::threads::wait_for_wake(timeout_microseconds));
}

void threads::cancel_wake()
{
	qos::threads::cancel_wake();
}

bool threads::wake(const std::uint32_t program, const std::uint32_t thread)
{
	return qos::threads::wake(program, thread);
}

bool threads::info(const std::uint32_t program, const std::uint32_t index, const std::span<char> out)
{
	if (out.size() != sizeof(ThreadInfo)) {
		return false;
	}
	const auto seen = qos::threads::seen(program, index);
	if (!seen) {
		return false;
	}
	const ThreadInfo info{seen->id, seen->cpu,
		seen->state == qos::threads::State::ENDED ? THREAD_ENDED : THREAD_RUNNING};
	memcpy(out.data(), &info, sizeof(info));
	return true;
}

namespace threads::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<threads::start>("start"),
	qos::module_api::export_function<threads::exit>("exit"),
	qos::module_api::export_function<threads::join>("join"),
	qos::module_api::export_function<threads::self>("self"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::uint32_t, std::span<char>)>(threads::info)>("info"),
	qos::module_api::export_function<threads::try_join>("try_join"),
	qos::module_api::export_function<threads::wait_while>("wait_while"),
	qos::module_api::export_function<threads::wake_waiting>("wake_waiting"),
	qos::module_api::export_function<threads::prepare_wake>("prepare_wake", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<threads::wait_for_wake>("wait_for_wake", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<threads::cancel_wake>("cancel_wake", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<threads::wake>("wake", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<threads::allocate_stack>("allocate_stack"),
	qos::module_api::export_function<threads::release_stack>("release_stack"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("threads"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace threads::detail

namespace qos::threads {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::threads::detail::INFO);
}

} // namespace qos::threads
