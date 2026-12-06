// fattest: tests FAT16 through the module fs (Docs/Fat16.md), on the test
// files tools/make_fat16.sh puts into its images. Reading first: names
// (8.3, lower case flags, long names, without regard to case), paths into
// subdirectories, reads of every size across sector and cluster
// boundaries, the end of a file, directories, names that don't exist.
// Then writing: overwriting, growing within a cluster, across clusters,
// into an empty file, by many clusters; what is refused. Prints every
// check that fails and a summary; exits with the number of failures.
//
//   fattest                 all of it: needs a fresh image (it changes the
//                           files for good; tools/make_fat16.sh makes one)
//   fattest grow FILE MARK  only: grow FILE (empty) to GROW_SIZE bytes in
//                           pieces of GROW_PIECE, a pattern of MARK, and
//                           check it; several at once on different files
//                           test writing on several processors
//
// Boot with a FAT16 disk: FAT=Output/qos_fat16.img ./run.sh (then fs
// serves every file from it), and run it from mods/startup.
#include "qos/modules/fs.h"
#include "qos/user/print.h"
#include "qos/user/user.h"

#include <charconv>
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
}

std::uint32_t write_text(const std::string_view path, const std::uint32_t offset, const std::string_view text)
{
	return fs::write(path, offset, std::span<const char>{text.data(), text.size()});
}

// Write pattern bytes [from, to) of pattern_byte into path at from, in pieces
bool write_pattern(const std::string_view path, const std::uint32_t from, const std::uint32_t to,
	const std::uint32_t piece, const std::uint32_t mark)
{
	for (std::uint32_t offset = from; offset < to; offset += piece) {
		const std::uint32_t size = piece < to - offset ? piece : to - offset;
		for (std::uint32_t i = 0; i < size; ++i) {
			buffer[i] = static_cast<char>(pattern_byte(offset + i) ^ mark);
		}
		if (fs::write(path, offset, std::span<const char>{buffer, size}) != size) {
			return false;
		}
	}
	return true;
}

// The whole file is the pattern (xor mark), size bytes
bool holds_pattern(const std::string_view path, const std::uint32_t size, const std::uint32_t mark)
{
	if (fs::size(path) != size) {
		return false;
	}
	constexpr std::uint32_t PIECE = 4096;
	for (std::uint32_t offset = 0; offset < size; offset += PIECE) {
		const std::uint32_t expected = PIECE < size - offset ? PIECE : size - offset;
		if (fs::read(path, offset, std::span<char>{buffer, PIECE}) != expected) {
			return false;
		}
		for (std::uint32_t i = 0; i < expected; ++i) {
			if (buffer[i] != static_cast<char>(pattern_byte(offset + i) ^ mark)) {
				return false;
			}
		}
	}
	return true;
}

void test_writing()
{
	check("overwrite inside", write_text("hello.txt"sv, 0, "J"sv) == 1
		&& reads_as("hello.txt"sv, "Jello from FAT16\n"sv));
	check("grow inside the cluster", write_text("HELLO.TXT"sv, 17, "and more\n"sv) == 9
		&& reads_as("hello.txt"sv, "Jello from FAT16\nand more\n"sv));
	check("overwrite across the old end", write_text("hello.txt"sv, 20, "MORE and then some\n"sv) == 19
		&& reads_as("hello.txt"sv, "Jello from FAT16\nandMORE and then some\n"sv));

	// pattern.bin: 20000 bytes in 10 clusters of 2KB (the last one 480 used): to 25000 = 13 clusters
	check("grow across clusters", write_pattern(PATTERN, PATTERN_SIZE, 25000, 5000, 0)
		&& holds_pattern(PATTERN, 25000, 0));
	check("grow from a cluster's end", write_pattern(PATTERN, 25000, 26624, 1624, 0)	// 26624 = 13 clusters exactly
		&& holds_pattern(PATTERN, 26624, 0));
	check("grow at a cluster boundary", write_pattern(PATTERN, 26624, 27000, 376, 0)
		&& holds_pattern(PATTERN, 27000, 0));

	check("an empty file grows", write_pattern("empty.txt"sv, 0, 3000, 3000, 0x5A)
		&& holds_pattern("empty.txt"sv, 3000, 0x5A));
	check("many clusters in pieces", write_pattern("docs/deeper/note.txt"sv, 0, 100000, 4000, 0x33)
		&& holds_pattern("docs/deeper/note.txt"sv, 100000, 0x33));
	check("the long name's file", write_text("A long file name.txt"sv, 17, "and written\n"sv) == 12
		&& reads_as("ALONGF~1.TXT"sv, "Only a long name\nand written\n"sv));

	check("a gap past the size", write_text("UPPER.TXT"sv, 18, "x"sv) == fs::NO_SIZE
		&& reads_as("UPPER.TXT"sv, "A plain 8.3 name\n"sv));
	check("a directory", write_text("docs"sv, 0, "x"sv) == fs::NO_SIZE);
	check("a file that doesn't exist", write_text("nope.txt"sv, 0, "x"sv) == fs::NO_SIZE);
	check("nothing", write_text("UPPER.TXT"sv, 0, ""sv) == 0 && reads_as("UPPER.TXT"sv, "A plain 8.3 name\n"sv));
}

constexpr std::uint32_t GROW_SIZE = 60000;
constexpr std::uint32_t GROW_PIECE = 1500;

bool parse(const std::string_view text, std::uint32_t &value)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc{} && end == text.data() + text.size() && !text.empty();
}

} // namespace fattest::detail

int main()
{
	const auto arguments = qos::user::arguments();
	if (arguments.size() == 3 && arguments[0] == "grow"sv) {
		std::uint32_t mark = 0;
		if (!fattest::detail::parse(arguments[2], mark)) {
			qos::user::println(qos::user::stream::err(), "usage: fattest [grow FILE MARK]");
			return -1;
		}
		fattest::detail::check("grow: written", fattest::detail::write_pattern(arguments[1], 0,
			fattest::detail::GROW_SIZE, fattest::detail::GROW_PIECE, mark));
		fattest::detail::check("grow: read back", fattest::detail::holds_pattern(arguments[1],
			fattest::detail::GROW_SIZE, mark));
		qos::user::println("fattest grow {}: {} checks, {} failed", arguments[1], fattest::detail::checks,
			fattest::detail::failures);
		return static_cast<int>(fattest::detail::failures);
	}
	fattest::detail::test_pattern();
	fattest::detail::test_names();
	fattest::detail::test_directories();
	fattest::detail::test_missing();
	fattest::detail::test_writing();
	qos::user::println("fattest: {} checks, {} failed", fattest::detail::checks, fattest::detail::failures);
	return static_cast<int>(fattest::detail::failures);
}
