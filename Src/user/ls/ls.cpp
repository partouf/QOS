// ls: list the root directory and, below it, every directory in it, in the
// style of ls -lR (one level: QOS directories hang off the root only), one
// entry per line: type ('-' file, 'd' directory), the owner's permissions
// (r, w, x, as ls -l shows them), the owning group (0 ... 9,
// Docs/FileSys.txt), size in bytes ('-' for a directory) and name.
//
// With names as arguments (qos::runtime::arguments()), it lists only
// those: a directory as "name:" and its entries, a file as its own line,
// and a name that doesn't exist as "ls: no such file or directory: name".
// -h gives sizes as ls -h does: in K, M, G (powers of 1024), rounded up,
// one decimal below 10 ("1.5K", "14K", "99K"). Exits with 0, 1 if a name
// doesn't exist, 2 for an unknown option.
#include "qos/modules/fs.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace ls::detail {

constexpr std::size_t SIZE_COLUMN = 7;

bool human_readable = false;	// -h

// size as ls -h writes it into text: its length
std::size_t human_size(std::uint64_t size, char *text)
{
	constexpr std::uint64_t UNIT = 1024;
	constexpr char SUFFIXES[] = {'K', 'M', 'G', 'T'};
	if (size < UNIT) {
		return static_cast<std::size_t>(std::to_chars(text, text + 16, size).ptr - text);
	}
	std::size_t suffix = 0;
	std::uint64_t divisor = UNIT;
	while (suffix + 1 < sizeof(SUFFIXES) && size >= divisor * UNIT) {
		divisor *= UNIT;
		++suffix;
	}
	std::size_t length = 0;
	// in tenths, rounded up: one decimal below 10, else whole units rounded up
	const std::uint64_t tenths = (size * 10 + divisor - 1) / divisor;
	if (tenths < 100) {
		length = static_cast<std::size_t>(std::to_chars(text, text + 16, tenths / 10).ptr - text);
		text[length++] = '.';
		text[length++] = static_cast<char>('0' + tenths % 10);
	} else {
		const std::uint64_t whole = (size + divisor - 1) / divisor;
		length = static_cast<std::size_t>(std::to_chars(text, text + 16, whole).ptr - text);
	}
	text[length++] = SUFFIXES[suffix];
	return length;
}

// "-r-x 4    9296 Hello" / "dr-x 4       - bin"
void print_entry(const std::filesystem::directory_entry &entry)
{
	char line[96];
	std::size_t at = 0;
	const auto status = entry.status();
	line[at++] = std::filesystem::is_directory(status) ? 'd' : '-';
	const auto permissions = status.permissions();
	const bool known = permissions != std::filesystem::perms::unknown;
	line[at++] = known && (permissions & std::filesystem::perms::owner_read) != std::filesystem::perms::none ? 'r' : '-';
	line[at++] = known && (permissions & std::filesystem::perms::owner_write) != std::filesystem::perms::none ? 'w' : '-';
	line[at++] = known && (permissions & std::filesystem::perms::owner_exec) != std::filesystem::perms::none ? 'x' : '-';
	line[at++] = ' ';

	// the group: std::filesystem has no place for it, fs::status does
	::fs::Entry details;
	line[at++] = ::fs::status(entry.path().native(), details) && details.group <= 9
		? static_cast<char>('0' + details.group) : '?';
	line[at++] = ' ';

	char size_text[16];
	std::size_t digits = 1;
	if (entry.is_directory()) {
		size_text[0] = '-';
	} else if (human_readable) {
		digits = human_size(entry.file_size(), size_text);
	} else {
		digits = static_cast<std::size_t>(
			std::to_chars(size_text, size_text + sizeof(size_text), entry.file_size()).ptr - size_text);
	}
	for (std::size_t i = digits; i < SIZE_COLUMN; ++i) {
		line[at++] = ' ';
	}
	for (std::size_t i = 0; i < digits; ++i) {
		line[at++] = size_text[i];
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
	qos::runtime::stream::out().write(std::string_view{line, at});
}

// The entries of directory
void list(const std::filesystem::path &directory)
{
	for (const auto &entry : std::filesystem::directory_iterator{directory}) {
		print_entry(entry);
	}
}

// What one argument names; false if it doesn't exist
bool list_argument(const std::string_view name)
{
	using namespace std::literals;
	const std::filesystem::path path{name};
	if (!std::filesystem::exists(path)) {
		qos::runtime::stream::err().write("ls: no such file or directory: "sv);
		qos::runtime::stream::err().write(name);
		qos::runtime::stream::err().write("\n"sv);
		return false;
	}
	if (!std::filesystem::is_directory(path)) {
		print_entry(std::filesystem::directory_entry{path});
		return true;
	}
	qos::runtime::stream::out().write(name);
	qos::runtime::stream::out().write(":\n"sv);
	list(path);
	return true;
}

} // namespace ls::detail

int main()
{
	using namespace std::literals;
	bool has_names = false;
	for (const std::string_view argument : qos::runtime::arguments()) {
		if (argument == "-h"sv) {
			ls::detail::human_readable = true;
		} else if (argument.size() > 1 && argument.front() == '-') {
			qos::runtime::stream::err().write("ls: unknown option: "sv);
			qos::runtime::stream::err().write(argument);
			qos::runtime::stream::err().write("\n"sv);
			return 2;
		} else {
			has_names = true;
		}
	}
	if (has_names) {
		bool all_found = true;
		for (const std::string_view argument : qos::runtime::arguments()) {
			if (argument != "-h"sv) {
				all_found = ls::detail::list_argument(argument) && all_found;
			}
		}
		return all_found ? 0 : 1;
	}

	ls::detail::list(""sv);
	for (const auto &entry : std::filesystem::directory_iterator{""}) {
		if (!entry.is_directory()) {
			continue;
		}
		// the iterator's path text only lives until it moves on: list the
		// directory with its own copy of it
		char path_copy[64];
		const auto entry_path = entry.path().native();
		const auto length = entry_path.size() < sizeof(path_copy) ? entry_path.size() : sizeof(path_copy);
		for (std::size_t i = 0; i < length; ++i) {
			path_copy[i] = entry_path[i];
		}
		const std::string_view directory{path_copy, length};
		qos::runtime::stream::out().write(directory);
		qos::runtime::stream::out().write(":\n"sv);
		ls::detail::list(directory);
	}
	return 0;
}
