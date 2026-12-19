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
// arguments) and does INT 0x81 with EAX = Id. A 64-bit program (the 64-bit
// image, Docs/LongMode.md) calls the export's trampoline itself, with the
// export's own type, so the arguments are where a call of the export puts
// them (registers, then the stack).

#include "qos/abi/syscall.h"

#include <cstdint>
#include <string_view>
#include <type_traits>

namespace qos::runtime {

// Id of the module export with this mangled name, or syscall::ERROR
std::uint32_t lookup_export(std::string_view name);

namespace detail {

// Called as stub(id, args...): takes the Id off the stack so the
// arguments sit right above the return address, as with a trampoline,
// does INT 0x81, and puts a word back where the Id was, because the
// caller removes as many words as it pushed.
void module_call_stub();

template <typename Function>
struct Caller;

template <typename Result, typename... Parameters>
struct Caller<Result(Parameters...)> {
	static Result call(const std::uint32_t id, const Parameters... arguments)
	{
#if defined(__x86_64__)
		if (id >= syscall::TRAMPOLINE_COUNT) {	// ERROR from lookup_export: no such trampoline
			if constexpr (!std::is_void_v<Result>) {
				return static_cast<Result>(syscall::ERROR);
			} else {
				return;
			}
		}
		using Export = Result(Parameters...);
		return reinterpret_cast<Export *>(syscall::trampoline_address(id))(arguments...);
#else
		using Stub = Result(std::uint32_t, Parameters...);
		return reinterpret_cast<Stub *>(&module_call_stub)(id, arguments...);
#endif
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
