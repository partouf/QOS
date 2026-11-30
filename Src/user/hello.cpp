// A first user program: QKernel loads it from the file Hello into its own
// address space and runs it in ring 3.
#include "qos/user.h"

using namespace std::literals;

extern "C" [[noreturn]] void _start()
{
	qos::user::debug_print("hello from a program on disk\n"sv);
	qos::user::exit(7);
}
