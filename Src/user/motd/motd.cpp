// motd: print the message of the day, the text file motd.txt. Reads it in
// pieces with fs::read (stateless: offset by offset) and prints each piece.
// Exits with the number of bytes printed, or 1 if there is no motd.txt.
#include "qos/modules/fs.h"
#include "qos/user.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

int main()
{
	char buffer[512];
	std::uint32_t offset = 0;
	for (;;) {
		const auto count = fs::read("motd.txt"sv, offset, buffer);
		if (count == fs::NO_SIZE) {
			qos::user::debug_print("motd: no motd.txt\n"sv);
			return 1;
		}
		if (count == 0) {
			return static_cast<int>(offset);
		}
		qos::user::debug_print({buffer, count});
		offset += count;
	}
}
