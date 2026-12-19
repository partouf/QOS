// Calling module exports looked up at run time (qos/runtime/module_call.h)
#include "qos/runtime/module_call.h"
#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

std::uint32_t lookup_export(const std::string_view name)
{
	return system_call(syscall::LOOKUP, reinterpret_cast<std::uintptr_t>(name.data()), name.size());
}

#if !defined(__x86_64__)	// (64-bit programs call the trampolines themselves)
namespace detail {

// Called as stub(id, args...): takes the Id off the stack so the
// arguments sit right above the return address, as with a trampoline,
// does INT 0x81, and puts a word back where the Id was, because the
// caller removes as many words as it pushed.
[[gnu::naked]] void module_call_stub()
{
	asm volatile(
		"pop ecx\n\t"			// return address
		"pop eax\n\t"			// Id
		"push ecx\n\t"		// [return address][arguments...]
		"int 0x81\n\t"
		"push dword ptr [esp]\n\t"	// [return][return][arguments...]
		"ret");
}

} // namespace detail
#endif

} // namespace qos::runtime
