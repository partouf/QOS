// The start of every user program (linked in from Src/user/runtime, see
// compile.sh): what crt1.o, crti.o and crtbegin.o do for a hosted C++
// program, cut down to what QOS programs need.
//
// QKernel enters _start in ring 3 after binding its imports, with the
// stack as if _start(block) had been called: the program's name and
// arguments (qos/abi/arguments.h) above it. _start keeps the block for
// qos::runtime::arguments() / program_name() (so constructors can use them
// too), runs the global constructors
// (.preinit_array, then .init_array, front to back, as user.ld collects
// them), calls int main() and exits with its result. Constructors may
// call module exports: imports are bound before the program starts.
//
// Destructors aren't run (yet): the compiler registers the destructor of
// every global or function-local static object with __cxa_atexit, which
// here only accepts it. Nothing runs them on exit.
#include "qos/runtime/program.h"

#include <cstdint>

int main();

namespace qos::runtime::runtime::detail {

using Constructor = void (*)();

void run_constructors(const Constructor *start, const Constructor *end)
{
	for (const Constructor *constructor = start; constructor != end; ++constructor) {
		(*constructor)();
	}
}

} // namespace qos::runtime::runtime::detail

// From user.ld
extern "C" const qos::runtime::runtime::detail::Constructor __preinit_array_start[], __preinit_array_end[];
extern "C" const qos::runtime::runtime::detail::Constructor __init_array_start[], __init_array_end[];

// The program's name and arguments, for qos/runtime/program.h; set first thing
const qos::arguments::Block *qos::runtime::detail::argument_block = nullptr;

// Identifies "this program" for __cxa_atexit (one per program or library)
extern "C" {
QOS_EXPORT void *__dso_handle = &__dso_handle;
}

// Register a destructor to run at exit: accepted, never run (see above)
extern "C" QOS_EXPORT int __cxa_atexit(void (*destructor)(void *), void *object, void *dso)
{
	return 0;
}

extern "C" [[noreturn]] void _start(const qos::arguments::Block *block)
{
	qos::runtime::detail::argument_block = block;
	qos::runtime::runtime::detail::run_constructors(__preinit_array_start, __preinit_array_end);
	qos::runtime::runtime::detail::run_constructors(__init_array_start, __init_array_end);
	qos::runtime::exit(static_cast<std::uint32_t>(main()));
}
