// fattest: tests reading FAT16 through the module fs (Docs/Fat16.md), on
// the test files tools/make_fat16.sh puts into its images: names (8.3,
// lower case flags, long names, without regard to case), paths into
// subdirectories, reads of every size across sector and cluster
// boundaries, the end of a file, directories, names that don't exist.
// Prints every check that fails and a summary; exits with the number of
// failures.
//
// Boot with a FAT16 disk: FAT=Output/qos_fat16.img ./run.sh (then fs
// serves every file from it), and run it from mods/startup.
#include "qos/modules/fs.h"
#include "qos/user/print.h"
#include "qos/user/user.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace fattest::detail {

constexpr std::string_view PATTERN = "pattern.bin";
constexpr std::uint32_t PATTERN_SIZE = 20000;

std::uint32_t checks;
std::uint32_t failures;
char buffer[PATTERN_SIZE + 64];

void check(const std::string_view what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		qos::user::println(qos::user::stream::err(), "fattest FAIL: {}", what);
	}
}

// What tools/make_fat16.sh writes into pattern.bin
char pattern_byte(const std::uint32_t at)
{
	return static_cast<char>((at + at / 256) & 255);
}

bool matches_pattern(const std::uint32_t offset, const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		if (buffer[i] != pattern_byte(offset + i)) {
			return false;
		}
	}
	return true;
}

// The whole file read as text equals expected
bool reads_as(const std::string_view path, const std::string_view expected)
{
	const auto count = fs::read(path, 0, std::span<char>{buffer, sizeof(buffer)});
	return count == expected.size() && std::string_view{buffer, count} == expected;
}

// Entry index of directory has this name and type
bool entry_is(const std::string_view directory, const std::uint32_t index, const std::string_view name,
	const fs::Type type)
{
	fs::Entry entry;
	return fs::entry(directory, index, entry) && entry.type == type
		&& std::string_view{entry.name, entry.name_length} == name;
}

void test_pattern()
{
	check("pattern.bin size", fs::size(PATTERN) == PATTERN_SIZE);
	check("PATTERN.BIN size (upper case)", fs::size("PATTERN.BIN"sv) == PATTERN_SIZE);
	const auto whole = fs::read(PATTERN, 0, std::span<char>{buffer, sizeof(buffer)});
	check("pattern.bin read whole", whole == PATTERN_SIZE && matches_pattern(0, PATTERN_SIZE));

	// the whole file in pieces of each size, across sectors (512) and clusters (2KB)
	constexpr std::uint32_t PIECES[] = {1, 7, 511, 512, 513, 2047, 2048, 2049, 4096, 6000};
	for (const auto piece : PIECES) {
		bool ok = true;
		for (std::uint32_t offset = 0; offset < PATTERN_SIZE && ok; offset += piece) {
			const auto expected = piece < PATTERN_SIZE - offset ? piece : PATTERN_SIZE - offset;
			const auto count = fs::read(PATTERN, offset, std::span<char>{buffer, piece});
			ok = count == expected && matches_pattern(offset, count);
		}
		char what[40];
		const auto end = fmt::format_to_n(what, sizeof(what), "pattern.bin in pieces of {}", piece).out;
		check(std::string_view{what, static_cast<std::size_t>(end - what)}, ok);
	}

	auto count = fs::read(PATTERN, PATTERN_SIZE - 10, std::span<char>{buffer, 100});
	check("pattern.bin: 10 bytes before the end", count == 10 && matches_pattern(PATTERN_SIZE - 10, 10));
	count = fs::read(PATTERN, PATTERN_SIZE, std::span<char>{buffer, 100});
	check("pattern.bin: at the end", count == 0);
	count = fs::read(PATTERN, PATTERN_SIZE + 5000, std::span<char>{buffer, 100});
	check("pattern.bin: past the end", count == 0);
	count = fs::read(PATTERN, 2047, std::span<char>{buffer, 2});
	check("pattern.bin: 2 bytes across a cluster", count == 2 && matches_pattern(2047, 2));
}

void test_names()
{
	check("hello.txt", reads_as("hello.txt"sv, "Hello from FAT16\n"sv));
	check("HELLO.TXT (upper case)", reads_as("HELLO.TXT"sv, "Hello from FAT16\n"sv));
	check("UPPER.TXT", reads_as("UPPER.TXT"sv, "A plain 8.3 name\n"sv));
	check("upper.txt (lower case)", reads_as("upper.txt"sv, "A plain 8.3 name\n"sv));
	check("long name", reads_as("A long file name.txt"sv, "Only a long name\n"sv));
	check("long name, other case", reads_as("a LONG file NAME.txt"sv, "Only a long name\n"sv));
	check("long name's 8.3 name", reads_as("ALONGF~1.TXT"sv, "Only a long name\n"sv));
	check("empty.txt size 0", fs::size("empty.txt"sv) == 0);
	check("empty.txt reads nothing", fs::read("empty.txt"sv, 0, std::span<char>{buffer, 16}) == 0);

	fs::Entry entry;
	check("status hello.txt: name in lower case",
		fs::status("hello.txt"sv, entry) && std::string_view{entry.name, entry.name_length} == "hello.txt"sv
		&& entry.type == fs::Type::REGULAR && entry.size == 17);
	check("status of a long name gives the long name",
		fs::status("ALONGF~1.TXT"sv, entry)
		&& std::string_view{entry.name, entry.name_length} == "A long file name.txt"sv);
}

void test_directories()
{
	check("docs/readme.txt", reads_as("docs/readme.txt"sv, "readme in a subdirectory\n"sv));
	check("docs/deeper/note.txt", reads_as("docs/deeper/note.txt"sv, "two levels down\n"sv));
	check("DOCS/Deeper/NOTE.TXT", reads_as("DOCS/Deeper/NOTE.TXT"sv, "two levels down\n"sv));
	check("docs is a directory", fs::type("docs"sv) == fs::Type::DIRECTORY);
	check("the root is a directory", fs::type(""sv) == fs::Type::DIRECTORY);
	check("docs has no size", fs::size("docs"sv) == fs::NO_SIZE);
	check("docs can't be read", fs::read("docs"sv, 0, std::span<char>{buffer, 16}) == fs::NO_SIZE);
	check("docs: entry 0 is deeper", entry_is("docs"sv, 0, "deeper"sv, fs::Type::DIRECTORY));
	check("docs: entry 1 is readme.txt", entry_is("docs"sv, 1, "readme.txt"sv, fs::Type::REGULAR));
	fs::Entry entry;
	check("docs: no entry 2 (no . and ..)", !fs::entry("docs"sv, 2, entry));
	check("a file has no entries", !fs::entry("hello.txt"sv, 0, entry));

	bool has_long_name = false;
	bool has_upper = false;
	for (std::uint32_t index = 0; fs::entry(""sv, index, entry); ++index) {
		const std::string_view name{entry.name, entry.name_length};
		has_long_name = has_long_name || name == "A long file name.txt"sv;
		has_upper = has_upper || name == "UPPER.TXT"sv;
	}
	check("the root lists the long name", has_long_name);
	check("the root lists UPPER.TXT", has_upper);
}

void test_missing()
{
	check("nope.txt doesn't exist", !fs::exists("nope.txt"sv) && fs::size("nope.txt"sv) == fs::NO_SIZE);
	check("nope.txt can't be read", fs::read("nope.txt"sv, 0, std::span<char>{buffer, 16}) == fs::NO_SIZE);
	check("docs/nope.txt", !fs::exists("docs/nope.txt"sv));
	check("a path through a file", !fs::exists("hello.txt/x"sv));
	check("a leading slash", !fs::exists("/hello.txt"sv));
	check("a trailing slash", !fs::exists("docs/"sv));
	check("two slashes", !fs::exists("docs//readme.txt"sv));
	check("nothing written (read-only for now)",
		fs::write("hello.txt"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE && reads_as("hello.txt"sv, "Hello from FAT16\n"sv));
}

} // namespace fattest::detail

int main()
{
	fattest::detail::test_pattern();
	fattest::detail::test_names();
	fattest::detail::test_directories();
	fattest::detail::test_missing();
	qos::user::println("fattest: {} checks, {} failed", fattest::detail::checks, fattest::detail::failures);
	return static_cast<int>(fattest::detail::failures);
}
