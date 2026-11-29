// C++ runtime support that g++ may call
#include "qos/qos.h"

// Called through the vtable slot of a pure virtual function, which only
// happens when an abstract class's function is called during construction
// or destruction. Trap: shows up as #UD in the exception handler.
extern "C" QOS_EXPORT void __cxa_pure_virtual()
{
	__builtin_trap();
}

// With -fno-exceptions, library code that would throw (e.g. the range
// check in std::string_view::substr) calls std::terminate instead. Trap.
namespace std {
[[noreturn]] void terminate() noexcept
{
	__builtin_trap();
}
} // namespace std
