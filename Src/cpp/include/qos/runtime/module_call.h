#pragma once

// For user programs (Src/user/): calling a module export looked up at run
// time.
//
// Functions that ring 0 modules export (qos/kernel/symbols.h) are normally just
// called: include the module's header (qos/modules/testmod.h) and call
// testmod::add(2, 3); the program links the module's import library
// (target_link_libraries(NAME PRIVATE testmod)) and QKernel binds the
// import when it loads the program. To look one up at run time instead
// (e.g. to see whether it exists):
//
//   const auto add = qos::runtime::lookup_export("_ZN7testmod3addEjj"sv);	// ERROR if missing
//   const auto five = qos::runtime::call<decltype(testmod::add)>(add, 2u, 3u);
//
// call() pushes the arguments the System V way and calls a stub that
// leaves the stack exactly as a trampoline does (return address, then the
// arguments) and does INT 0x81 with EAX = Id.

#include "qos/runtime/system_call.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

// Id of the module export with this mangled name, or syscall::ERROR
inline std::uint32_t lookup_export(const std::string_view name)
{
	return system_call(syscall::LOOKUP, reinterpret_cast<std::uintptr_t>(name.data()), name.size());
}

namespace detail {

// Called as stub(id, args...): takes the Id off the stack so the
// arguments sit right above the return address, as with a trampoline,
// does INT 0x81, and puts a word back where the Id was, because the
// caller removes as many words as it pushed.
[[gnu::naked]] inline void module_call_stub()
{
	asm volatile(
		"pop ecx\n\t"			// return address
		"pop eax\n\t"			// Id
		"push ecx\n\t"		// [return address][arguments...]
		"int 0x81\n\t"
		"push dword ptr [esp]\n\t"	// [return][return][arguments...]
		"ret");
}

template <typename Function>
struct Caller;

template <typename Result, typename... Parameters>
struct Caller<Result(Parameters...)> {
	static Result call(const std::uint32_t id, const Parameters... arguments)
	{
		using Stub = Result(std::uint32_t, Parameters...);
		return reinterpret_cast<Stub *>(&module_call_stub)(id, arguments...);
	}
};

} // namespace detail

// Call the export with this Id; Function is its type, e.g.
// decltype(testmod::add). syscall::ERROR if the kernel refuses the call.
template <typename Function, typename... Arguments>
auto call(const std::uint32_t id, const Arguments... arguments)
{
	return detail::Caller<Function>::call(id, arguments...);
}

} // namespace qos::runtime
