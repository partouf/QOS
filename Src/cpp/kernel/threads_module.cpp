// QKernel's module threads: threads in programs (interface
// qos/modules/threads.h, QKernel's side qos/kernel/threads.h,
// Docs/Threads.md). compile.sh makes its import library Output/libthreads.so
// from QKernel's objects. Only the entry point so far.
#include "qos/kernel/threads.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/modules/threads.h"

#include <cstdint>

std::uint32_t threads::start(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uint32_t, std::uint32_t,
	std::uint32_t)
{
	return FAILED;
}

namespace threads::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<threads::start>("start"),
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
