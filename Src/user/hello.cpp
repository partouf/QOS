// A first user program: QKernel loads it from the file Hello into its own
// address space and runs it in ring 3. It calls the module export
// testmod.add and exits with the result.
#include "qos/modules/testmod.h"
#include "qos/user.h"

using namespace std::literals;

extern "C" [[noreturn]] void _start()
{
	qos::user::debug_print("hello from a program on disk\n"sv);
	const auto add = qos::user::lookup("testmod.add"sv);
	qos::user::exit(qos::user::call<decltype(testmod::add)>(add, 2u, 5u));
}
