// A first user program: QKernel loads it from the file Hello into its own
// address space and runs it in ring 3. A global initialised by calling
// testmod::add (an export of the ring 0 module testmod, imported and bound
// by QKernel when it loads the program) tests global constructors. It
// lists the files, through std::filesystem::directory_iterator (QOS's
// <filesystem> on top of the module fs), and returns their total size as
// its exit code.
#include "qos/modules/testmod.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <cstdint>
#include <filesystem>

using namespace std::literals;

const std::uint32_t five = testmod::add(2, 3);	// runs before main()

int main()
{
	int total_size = 0;
	qos::user::stream::out().write("hello from a program on disk\n"sv);
	qos::user::stream::out().write("files:"sv);
	for (const auto &entry : std::filesystem::directory_iterator{""}) {
		qos::user::stream::out().write(" "sv);
		qos::user::stream::out().write(entry.path().native());
		// qos::user::debug_print(fmt::format(" ({} bytes)", entry.file_size()));
		total_size += static_cast<int>(entry.file_size());
	}
	qos::user::stream::out().write("\n"sv);
	// return static_cast<int>(testmod::add(five, 2));
	return total_size;
}
