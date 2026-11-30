// ls: list the root directory in the style of ls -l, one entry per line:
// type ('-' file, 'd' directory), size in bytes ('-' for a directory) and
// name. QKernel runs it at boot; it takes no arguments yet (programs get
// no command line). Exits with the number of entries.
#include "qos/user.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace ls::detail {

constexpr std::size_t SIZE_COLUMN = 7;

// "- 16456 QKernel" / "d       - bin"
void print_entry(const std::filesystem::directory_entry &entry)
{
	char line[96];
	std::size_t at = 0;
	line[at++] = entry.is_directory() ? 'd' : '-';
	line[at++] = ' ';

	char number[16];
	std::size_t digits = 1;
	if (entry.is_directory()) {
		number[0] = '-';
	} else {
		digits = static_cast<std::size_t>(
			std::to_chars(number, number + sizeof(number), entry.file_size()).ptr - number);
	}
	for (std::size_t i = digits; i < SIZE_COLUMN; ++i) {
		line[at++] = ' ';
	}
	for (std::size_t i = 0; i < digits; ++i) {
		line[at++] = number[i];
	}
	line[at++] = ' ';

	const auto name = entry.path().native();
	for (std::size_t i = 0; i < name.size() && at < sizeof(line) - 1; ++i) {
		line[at++] = name[i];
	}
	line[at++] = '\n';
	qos::user::debug_print({line, at});
}

} // namespace ls::detail

int main()
{
	int count = 0;
	for (const auto &entry : std::filesystem::directory_iterator{""}) {
		ls::detail::print_entry(entry);
		++count;
	}
	return count;
}
