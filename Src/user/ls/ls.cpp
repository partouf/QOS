// ls: list the root directory and, below it, every directory in it, in the
// style of ls -lR (one level: QOS directories hang off the root only), one
// entry per line: type ('-' file, 'd' directory), the owner's permissions
// (r, w, x, as ls -l shows them), size in bytes ('-' for a directory) and
// name.
//
// With arguments (qos::user::arguments()), it lists only those: a
// directory as "name:" and its entries, a file as its own line, and a name
// that doesn't exist as "ls: no such file or directory: name". Exits with
// the number of entries printed.
#include "qos/user.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace ls::detail {

constexpr std::size_t SIZE_COLUMN = 7;

// "-r-x   9296 Hello" / "dr-x      - bin"
void print_entry(const std::filesystem::directory_entry &entry)
{
	using std::filesystem::perms;
	char line[96];
	std::size_t at = 0;
	const auto status = entry.status();
	line[at++] = std::filesystem::is_directory(status) ? 'd' : '-';
	const auto permissions = status.permissions();
	const bool known = permissions != perms::unknown;
	line[at++] = known && (permissions & perms::owner_read) != perms::none ? 'r' : '-';
	line[at++] = known && (permissions & perms::owner_write) != perms::none ? 'w' : '-';
	line[at++] = known && (permissions & perms::owner_exec) != perms::none ? 'x' : '-';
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

	// the name without its directory
	auto name = entry.path().native();
	if (const auto slash = name.rfind('/'); slash != std::string_view::npos) {
		name.remove_prefix(slash + 1);
	}
	for (std::size_t i = 0; i < name.size() && at < sizeof(line) - 1; ++i) {
		line[at++] = name[i];
	}
	line[at++] = '\n';
	qos::user::debug_print({line, at});
}

// The entries of directory; the number printed
int list(const std::filesystem::path &directory)
{
	int count = 0;
	for (const auto &entry : std::filesystem::directory_iterator{directory}) {
		print_entry(entry);
		++count;
	}
	return count;
}

// What one argument names; the number of entries printed
int list_argument(const std::string_view name)
{
	using namespace std::literals;
	const std::filesystem::path path{name};
	if (!std::filesystem::exists(path)) {
		qos::user::debug_print("ls: no such file or directory: "sv);
		qos::user::debug_print(name);
		qos::user::debug_print("\n"sv);
		return 0;
	}
	if (!std::filesystem::is_directory(path)) {
		print_entry(std::filesystem::directory_entry{path});
		return 1;
	}
	qos::user::debug_print(name);
	qos::user::debug_print(":\n"sv);
	return list(path);
}

} // namespace ls::detail

int main()
{
	using namespace std::literals;
	if (!qos::user::arguments().empty()) {
		int count = 0;
		for (const std::string_view argument : qos::user::arguments()) {
			count += ls::detail::list_argument(argument);
		}
		return count;
	}

	int count = ls::detail::list(""sv);
	for (const auto &entry : std::filesystem::directory_iterator{""}) {
		if (!entry.is_directory()) {
			continue;
		}
		// the iterator's text only lives until it moves on: list the
		// directory with its own copy of the name
		char name[64];
		const auto text = entry.path().native();
		const auto length = text.size() < sizeof(name) ? text.size() : sizeof(name);
		for (std::size_t i = 0; i < length; ++i) {
			name[i] = text[i];
		}
		const std::string_view directory{name, length};
		qos::user::debug_print(directory);
		qos::user::debug_print(":\n"sv);
		count += ls::detail::list(directory);
	}
	return count;
}
