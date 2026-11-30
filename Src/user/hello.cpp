// A first user program: QKernel loads it from the file Hello into its own
// address space and runs it in ring 3. It calls testmod::add, an export of
// the ring 0 module testmod (an import, bound by QKernel when it loads the
// program), and exits with the result.
#include "qos/modules/testmod.h"
#include "qos/user.h"

using namespace std::literals;

extern "C" [[noreturn]] void _start()
{
	qos::user::debug_print("hello from a program on disk\n"sv);
	qos::user::debug_symbols();
	qos::user::exit(testmod::add(2, 5));
}
