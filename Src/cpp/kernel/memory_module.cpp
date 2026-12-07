// QKernel's module memory: the kernel heap for modules (interface
// qos/modules/memory.h, QKernel's side qos/kernel/heap.h). compile.sh makes
// its import library Output/libmemory.so from QKernel's objects, like
// libdebug.so.
#include "qos/kernel/heap.h"
#include "qos/abi/module_api.h"
#include "qos/modules/memory.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

std::uintptr_t memory::allocate(const std::uint32_t size)
{
	return reinterpret_cast<std::uintptr_t>(qos::heap::allocate(size));
}

void memory::free(const std::uintptr_t block)
{
	qos::heap::free(reinterpret_cast<void *>(block));
}

std::uint32_t memory::used()
{
	return qos::heap::used();
}

std::uint32_t memory::mapped()
{
	return qos::heap::mapped();
}

namespace memory::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<memory::allocate>("allocate", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::free>("free", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::used>("used", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<memory::mapped>("mapped", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("memory"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace memory::detail

namespace qos::heap {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::memory::detail::INFO);
}

} // namespace qos::heap
