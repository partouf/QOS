// A first ring 0 module: self-contained, uses nothing from the kernel.
// QKernel loads it from the file testmod into the module area and calls
// its entry point qos_module(), which returns the module's ModuleInfo
// (qos/abi/module_api.h). Its interface, shared with user programs, is
// qos/modules/testmod.h. The pointers in ModuleInfo and the export table
// make the linker emit R_386_RELATIVE relocations, so loading it also
// tests relocation.
#include "qos/modules/testmod.h"
#include "qos/abi/module_api.h"

#include <cstdint>

std::uint32_t testmod::add(const std::uint32_t a, const std::uint32_t b)
{
	return a + b;
}

namespace testmod::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<testmod::add>("add"),
};

} // namespace testmod::detail

QOS_MODULE("testmod", testmod::detail::EXPORTS, nullptr, 0);
