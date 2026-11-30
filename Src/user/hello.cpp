// A first user program: QKernel loads it from the file Hello into its own
// address space and runs it in ring 3. A global initialised by calling
// testmod::add (an export of the ring 0 module testmod, imported and bound
// by QKernel when it loads the program) tests global constructors; main()
// returns 7, Hello's exit code. It also asks, through std::filesystem (QOS's
// <filesystem> on top of the module fs), whether the file Hello exists.
#include "qos/modules/testmod.h"
#include "qos/user.h"

#include <cstdint>
#include <filesystem>

using namespace std::literals;

const std::uint32_t five = testmod::add(2, 3);	// runs before main()

int main()
{
	qos::user::debug_print("hello from a program on disk\n"sv);
	qos::user::debug_print(std::filesystem::exists("Hello") ? "std::filesystem::exists(\"Hello\"): yes\n"sv
						       : "std::filesystem::exists(\"Hello\"): no\n"sv);
	return static_cast<int>(testmod::add(five, 2));
}
