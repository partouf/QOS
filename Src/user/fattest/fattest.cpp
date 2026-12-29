// fattest: tests FAT16 and FAT32 through the module fs (Docs/Fat16.md,
// Docs/Fat32.md), on the test files tools/make_fat16.sh and
// tools/make_fat32.sh put into their images (tools/fat_test_files.sh). Reading first: names
// (8.3, lower case flags, long names, without regard to case), paths into
// subdirectories, reads of every size across sector and cluster
// boundaries, the end of a file, directories, names that don't exist.
// Then writing: overwriting, growing within a cluster, across clusters,
// into an empty file, by many clusters; what is refused. Then creating and
// removing files: names, a subdirectory growing by a cluster, deleted
// slots used again, long names (a long name and an alias where a name
// doesn't fit 8.3). Then renaming and moving them, and QOS's executable mark
// (the alias's extension QX: fs::set_flags). Prints every check that fails and a summary; exits
// with the number of failures.
//
//   fattest                 all of it: needs a fresh image (it changes the
//                           files for good; tools/make_fat16.sh makes one)
//   fattest grow FILE MARK  only: grow FILE (empty; created if missing,
//                           also on the QOS format) to GROW_SIZE bytes in
//                           pieces of GROW_PIECE, a pattern of MARK, and
//                           check it; several at once on different files
//                           test writing on several processors
//   fattest fill FILE       only: write FILE (it is created) until the
//                           volume is full, check it, remove it and fill
//                           again to the same size (qos_fat16_small.img)
//   fattest directories [BASE]  only: fs::make_directory under BASE (a
//                           directory: "data", the data partition; without
//                           it the root): on FAT and ext4 any depth, a long name, a
//                           directory growing past its first cluster; on
//                           the QOS format only in the root; there an
//                           empty one removed (rmdir), on the QOS format
//                           not: on a scratch image
//   fattest big FILE        only: sizes and offsets past 32 bits, on FILE
//                           (it is changed for good), made beforehand,
//                           sparse on the build machine: on ext4 one of
//                           more than 4GB + 1MB, zeros around 4GB; on
//                           FAT32 one of 1000 bytes less than 4GB
//
// Boot with a FAT disk: FAT=Output/qos_fat16.img ./run.sh (or
// qos_fat32.img; then fs serves every file from it), and run it from
// mods/startup (built before the image is made: QOS loads it from there).
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <charconv>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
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
		qos::runtime::println(qos::runtime::stream::err(), "fattest FAIL: {}", what);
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
	std::string entry_name;
	return fs::entry(directory, index, entry, entry_name) && entry.type == type
		&& entry_name == name;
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

	std::string entry_name;
	check("status hello.txt: name in lower case",
		fs::status("hello.txt"sv, entry, entry_name) && entry_name == "hello.txt"sv
		&& entry.type == fs::Type::REGULAR && entry.size == 17);
	check("status of a long name gives the long name",
		fs::status("ALONGF~1.TXT"sv, entry, entry_name)
		&& entry_name == "A long file name.txt"sv);
}

void test_directories()
{
	check("docs/readme.txt", reads_as("docs/readme.txt"sv, "readme in a subdirectory\n"sv));
	check("docs/deeper/note.txt", reads_as("docs/deeper/note.txt"sv, "two levels down\n"sv));
	check("DOCS/Deeper/NOTE.TXT", reads_as("DOCS/Deeper/NOTE.TXT"sv, "two levels down\n"sv));
	fs::Entry entry;
	std::string entry_name;
	check("docs is a directory", fs::status("docs"sv, entry, entry_name) && entry.type == fs::Type::DIRECTORY);
	check("the root is a directory", fs::status(""sv, entry, entry_name) && entry.type == fs::Type::DIRECTORY);
	check("docs has no size", fs::size("docs"sv) == fs::NO_SIZE);
	check("docs can't be read", fs::read("docs"sv, 0, std::span<char>{buffer, 16}) == fs::FAILED);
	check("docs: entry 0 is deeper", entry_is("docs"sv, 0, "deeper"sv, fs::Type::DIRECTORY));
	check("docs: entry 1 is readme.txt", entry_is("docs"sv, 1, "readme.txt"sv, fs::Type::REGULAR));
	check("docs: no entry 2 (no . and ..)", !fs::entry("docs"sv, 2, entry, entry_name));
	check("a file has no entries", !fs::entry("hello.txt"sv, 0, entry, entry_name));

	bool has_long_name = false;
	bool has_upper = false;
	for (std::uint32_t index = 0; fs::entry(""sv, index, entry, entry_name); ++index) {
		const std::string_view name{entry_name};
		has_long_name = has_long_name || name == "A long file name.txt"sv;
		has_upper = has_upper || name == "UPPER.TXT"sv;
	}
	check("the root lists the long name", has_long_name);
	check("the root lists UPPER.TXT", has_upper);
}

void test_missing()
{
	check("nope.txt doesn't exist", !fs::exists("nope.txt"sv) && fs::size("nope.txt"sv) == fs::NO_SIZE);
	check("nope.txt can't be read", fs::read("nope.txt"sv, 0, std::span<char>{buffer, 16}) == fs::FAILED);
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

	check("a gap past the size", write_text("UPPER.TXT"sv, 18, "x"sv) == fs::FAILED
		&& reads_as("UPPER.TXT"sv, "A plain 8.3 name\n"sv));
	check("a directory", write_text("docs"sv, 0, "x"sv) == fs::FAILED);
	check("a file that doesn't exist", write_text("nope.txt"sv, 0, "x"sv) == fs::FAILED);
	check("nothing", write_text("UPPER.TXT"sv, 0, ""sv) == 0 && reads_as("UPPER.TXT"sv, "A plain 8.3 name\n"sv));
}

// Entries of directory
std::uint32_t entry_count(const std::string_view directory)
{
	fs::Entry entry;
	std::string entry_name;
	std::uint32_t count = 0;
	while (fs::entry(directory, count, entry, entry_name)) {
		++count;
	}
	return count;
}

// "docs/deeper/fNN.txt" into text
std::string_view numbered_path(char (&text)[32], const std::uint32_t number)
{
	const auto end = fmt::format_to_n(text, sizeof(text), "docs/deeper/f{}.txt", number).out;
	return std::string_view{text, static_cast<std::size_t>(end - text)};
}

void test_create_remove()
{
	check("create new.txt", fs::create("new.txt"sv) && fs::exists("new.txt"sv) && fs::size("new.txt"sv) == 0);
	check("write into it", write_text("new.txt"sv, 0, "made by QOS\n"sv) == 12
		&& reads_as("NEW.TXT"sv, "made by QOS\n"sv));
	check("create it again", !fs::create("new.txt"sv) && !fs::create("NEW.TXT"sv));
	check("create a long name's 8.3 name", !fs::create("alongf~1.txt"sv));
	// names that don't fit 8.3: a long name and an alias (NAME~N.EXT)
	fs::Entry made;
	std::string made_name;
	// names compare without case on FAT: "New.txt" is new.txt, which exists
	check("another case of a name: refused", !fs::create("New.txt"sv));
	check("mixed case: a long name", fs::create("Mixed.txt"sv) && fs::status("MIXED.TXT"sv, made, made_name)
		&& made_name == "Mixed.txt"sv && fs::exists("MIXED~1.TXT"sv));
	check("too long for 8.3: long names", fs::create("toolongname.txt"sv) && fs::create("name.text"sv)
		&& fs::exists("TOOLON~1.TXT"sv) && fs::exists("NAME~1.TEX"sv));
	check("two dots: a long name", fs::create("a.b.c"sv) && fs::exists("a.b.c"sv));
	check("a space: a long name", fs::create("sp ace.txt"sv) && fs::exists("sp ace.txt"sv));
	check("a 40-character name (4 parts)", fs::create("a name of forty characters, to the end.x"sv)
		&& fs::status("A NAME OF FORTY CHARACTERS, TO THE END.X"sv, made, made_name)
		&& made_name == "a name of forty characters, to the end.x"sv);
	check("the long names removed", fs::remove("Mixed.txt"sv) && fs::remove("toolongname.txt"sv) && fs::remove("name.text"sv)
		&& fs::remove("a.b.c"sv) && fs::remove("sp ace.txt"sv) && fs::remove("a name of forty characters, to the end.x"sv)
		&& !fs::exists("MIXED~1.TXT"sv));
	check("a bad character refused", !fs::create("bad*.txt"sv) && !fs::create("bad?"sv));
	check("an empty extension refused", !fs::create("noext."sv));
	check("no such directory", !fs::create("nodir/x.txt"sv));
	fs::Entry entry;
	std::string entry_name;
	check("each part in its own case", fs::create("docs/new2.TXT"sv) && fs::status("docs/new2.TXT"sv, entry, entry_name)
		&& entry_name == "new2.TXT"sv);

	// docs/deeper: ".", "..", note.txt, then 70 more: past the 64 slots of a 2KB cluster
	bool created = true;
	char text[32];
	for (std::uint32_t i = 0; i < 70 && created; ++i) {
		created = fs::create(numbered_path(text, i));
	}
	check("70 files in a subdirectory (it grows by a cluster)", created && entry_count("docs/deeper"sv) == 71);
	check("the last one is there", fs::exists(numbered_path(text, 69)) && write_text(numbered_path(text, 69), 0, "69"sv) == 2
		&& reads_as(numbered_path(text, 69), "69"sv));
	bool removed = true;
	for (std::uint32_t i = 0; i < 70 && removed; ++i) {
		removed = fs::remove(numbered_path(text, i));
	}
	check("remove the 70", removed && entry_count("docs/deeper"sv) == 1);
	check("note.txt still there", holds_pattern("docs/deeper/note.txt"sv, 100000, 0x33));

	check("remove UPPER.TXT", fs::remove("UPPER.TXT"sv) && !fs::exists("UPPER.TXT"sv));
	check("remove it again", !fs::remove("UPPER.TXT"sv));
	check("remove a long name", fs::remove("A long file name.txt"sv) && !fs::exists("ALONGF~1.TXT"sv)
		&& !fs::exists("A long file name.txt"sv));
	check("remove a directory with a file in it refused", !fs::remove("docs"sv) && fs::exists("docs/readme.txt"sv));
	check("remove what isn't there", !fs::remove("nope.txt"sv));
	check("create in a deleted slot", fs::create("upper.txt"sv) && write_text("upper.txt"sv, 0, "again\n"sv) == 6
		&& reads_as("UPPER.TXT"sv, "again\n"sv));
}

// Write FILE until the volume is full; the bytes written
std::uint32_t fill(const std::string_view path)
{
	constexpr std::uint32_t PIECE = 4000;
	std::uint32_t total = 0;
	while (true) {
		for (std::uint32_t i = 0; i < PIECE; ++i) {
			buffer[i] = pattern_byte(total + i);
		}
		const auto written = fs::write(path, total, std::span<const char>{buffer, PIECE});
		if (written == fs::FAILED) {
			return 0;
		}
		total += written;
		if (written < PIECE) {
			return total;
		}
	}
}

int fill_test(const std::string_view path)
{
	check("fill: create", fs::create(path));
	const auto first = fill(path);
	check("fill: something written", first > 0);
	check("fill: the size is what was written", fs::size(path) == first);
	check("fill: full now", write_text(path, first, "x"sv) == 0 && fs::size(path) == first);
	check("fill: read back", holds_pattern(path, first, 0));
	check("fill: remove", fs::remove(path) && !fs::exists(path));
	check("fill: create again", fs::create(path));
	const auto second = fill(path);
	check("fill: the same again (remove freed every cluster)", second == first);
	qos::runtime::println("fattest fill {}: {} bytes, {} checks, {} failed", path, first, checks, failures);
	return static_cast<int>(failures);
}

constexpr std::uint32_t GROW_SIZE = 60000;
constexpr std::uint32_t GROW_PIECE = 1500;

bool parse(const std::string_view text, std::uint32_t &value)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc{} && end == text.data() + text.size() && !text.empty();
}

void test_rename()
{
	fs::Entry entry;
	std::string entry_name;
	check("rename: make r1.txt", fs::create("r1.txt"sv) && write_text("r1.txt"sv, 0, "rename me\n"sv) == 10);
	check("rename it", fs::rename("r1.txt"sv, "r2.txt"sv) && !fs::exists("r1.txt"sv) && reads_as("r2.txt"sv, "rename me\n"sv));
	check("another case", fs::rename("r2.txt"sv, "R2.TXT"sv) && fs::status("r2.txt"sv, entry, entry_name)
		&& entry_name == "R2.TXT"sv && reads_as("R2.TXT"sv, "rename me\n"sv));
	check("move into docs", fs::rename("R2.TXT"sv, "docs/moved.txt"sv) && !fs::exists("R2.TXT"sv)
		&& reads_as("docs/moved.txt"sv, "rename me\n"sv));
	check("rename over a file: replaced", fs::create("docs/target.txt"sv) && write_text("docs/target.txt"sv, 0, "old\n"sv) == 4
		&& fs::rename("docs/moved.txt"sv, "docs/target.txt"sv) && !fs::exists("docs/moved.txt"sv)
		&& reads_as("docs/target.txt"sv, "rename me\n"sv));
	check("to a long name", fs::rename("docs/target.txt"sv, "docs/A longer name.txt"sv)
		&& reads_as("docs/a longer NAME.txt"sv, "rename me\n"sv) && fs::rename("docs/A longer name.txt"sv, "docs/target.txt"sv));
	check("a directory refused", !fs::rename("docs/deeper"sv, "deeper"sv) && !fs::rename("docs/target.txt"sv, "docs"sv));
	check("a missing file refused", !fs::rename("nope.txt"sv, "nope2.txt"sv));
	check("a missing directory refused", !fs::rename("docs/target.txt"sv, "nodir/x.txt"sv));
	const auto hello_size = fs::size("hello.txt"sv);	// test_writing changed it
	check("hello.txt renamed", hello_size != fs::NO_SIZE && fs::rename("hello.txt"sv, "hi.txt"sv)
		&& !fs::exists("hello.txt"sv) && fs::size("hi.txt"sv) == hello_size);
	check("remove them", fs::remove("docs/target.txt"sv) && fs::remove("hi.txt"sv));
}

// QOS's executable mark: the alias's extension QX (Docs/Fat32.md)
void test_executable()
{
	fs::Entry entry;
	std::string entry_name;
	check("executable: a new file isn't", fs::create("prog"sv) && fs::status("prog"sv, entry, entry_name)
		&& (entry.flags & fs::EXECUTABLE) == 0);
	check("set_flags marks it", fs::set_flags("prog"sv, fs::EXECUTABLE) && fs::status("prog"sv, entry, entry_name)
		&& (entry.flags & fs::EXECUTABLE) != 0 && entry_name == "prog"sv
		&& fs::exists("PROG~1.QX"sv));
	check("renamed, it stays executable", fs::rename("prog"sv, "a longer program name"sv)
		&& fs::status("a longer program name"sv, entry, entry_name) && (entry.flags & fs::EXECUTABLE) != 0);
	check("set_flags unmarks it", fs::set_flags("a longer program name"sv, 0)
		&& fs::status("a longer program name"sv, entry, entry_name) && (entry.flags & fs::EXECUTABLE) == 0);
	check("notes.qx isn't executable", fs::create("notes.qx"sv) && fs::status("notes.qx"sv, entry, entry_name)
		&& (entry.flags & fs::EXECUTABLE) == 0);
	check("remove them", fs::remove("a longer program name"sv) && fs::remove("notes.qx"sv));
}

constexpr std::uint64_t FOUR_GB = std::uint64_t{1} << 32;

bool holds(const std::string_view path, const std::uint64_t offset, const std::string_view text)
{
	return fs::read(path, offset, std::span<char>{buffer, text.size()}) == text.size() && std::string_view{buffer, text.size()} == text;
}

// The same file through libposix
void test_big_posix(const std::string_view path, const std::uint64_t size)
{
	const auto name = "/" + std::string{path};
	const int file = open(name.c_str(), O_RDWR);
	struct stat status{};
	check("big: open and fstat", file >= 0 && fstat(file, &status) == 0 && status.st_size == static_cast<off_t>(size));
	check("big: std::filesystem::file_size", std::filesystem::file_size(std::filesystem::path{name}) == size);
	check("big: lseek to the end", lseek(file, 0, SEEK_END) == static_cast<off_t>(size));
	constexpr auto AT = static_cast<off_t>(FOUR_GB - 3);
	char text[7] = {};
	check("big: pwrite and pread across 4GB", pwrite(file, "acrosss", sizeof(text), AT) == sizeof(text)
		&& pread(file, text, sizeof(text), AT) == sizeof(text) && std::string_view{text, sizeof(text)} == "acrosss"sv);
	check("big: lseek past 4GB, read on from there", lseek(file, AT + 3, SEEK_SET) == AT + 3 && read(file, text, 4) == 4
		&& std::string_view{text, 4} == "osss"sv && lseek(file, 0, SEEK_CUR) == AT + 7);
	check("big: lseek before the start refused", lseek(file, -1, SEEK_SET) == -1);
	check("big: ftruncate longer, zeros", ftruncate(file, static_cast<off_t>(size) + 10) == 0 && fs::size(path) == size + 10
		&& holds(path, size, std::string_view{"\0\0\0\0\0\0\0\0\0\0", 10}));
	check("big: ftruncate just past 4GB", ftruncate(file, static_cast<off_t>(FOUR_GB) + 2) == 0 && fs::size(path) == FOUR_GB + 2);
	close(file);
}

int big_test(const std::string_view path)
{
	const auto size = fs::size(path);
	fs::Space space;
	fs::Entry entry{};
	check("big: status gives the size too", fs::status(path, entry) && entry.size == size && entry.type == fs::Type::REGULAR);
	const std::string start{buffer, fs::read(path, 0, std::span<char>{buffer, 16})};
	if (fs::space(path, space) && space.kind == fs::VolumeKind::EXT4) {
		check("big: more than 4GB + 1MB", size != fs::NO_SIZE && size > FOUR_GB + 1024 * 1024);
		check("big: across 4GB", fs::write(path, FOUR_GB - 5, "0123456789"sv) == 10 && holds(path, FOUR_GB - 5, "0123456789"sv));
		check("big: past 4GB", fs::write(path, FOUR_GB + 4096, "far"sv) == 3 && holds(path, FOUR_GB + 4096, "far"sv));
		check("big: at its end", fs::write(path, size, "end"sv) == 3 && fs::size(path) == size + 3 && holds(path, size, "end"sv));
		check("big: past its end refused", fs::write(path, size + 4, "x"sv) == fs::FAILED);
		check("big: its start untouched", holds(path, 0, start));
		test_big_posix(path, size + 3);
		check("big: its start still untouched", holds(path, 0, start));
	} else {
		check("big: 1000 bytes less than 4GB", size == FOUR_GB - 1000);
		check("big: what fits below 4GB", fs::write(path, size, std::span<const char>{buffer, 2000}) == 999
			&& fs::size(path) == FOUR_GB - 1);
		check("big: full", fs::write(path, FOUR_GB - 1, "x"sv) == 0 && fs::write(path, FOUR_GB, "x"sv) == fs::FAILED);
		check("big: nothing past it", fs::read(path, FOUR_GB, std::span<char>{buffer, 16}) == 0
			&& fs::read(path, FOUR_GB + 5, std::span<char>{buffer, 16}) == 0);
		check("big: not cut to more than 4GB", !fs::truncate(path, FOUR_GB + 5) && fs::size(path) == FOUR_GB - 1);
		check("big: its start untouched", holds(path, 0, start));
	}
	qos::runtime::println("fattest big {}: {} checks, {} failed", path, checks, failures);
	return static_cast<int>(failures);
}

// BASE/name, or name in the root
std::string in(const std::string_view base, const std::string_view name)
{
	return base.empty() ? std::string{name} : std::string{base} + "/" + std::string{name};
}

bool is_empty_directory(const std::string_view path)
{
	fs::Entry entry;
	std::string entry_name;
	return fs::status(path, entry, entry_name) && entry.type == fs::Type::DIRECTORY && !fs::entry(path, 0, entry, entry_name);
}

// The checks every volume passes
void test_making_directories(const std::string_view base)
{
	const auto made = in(base, "mkdir.tst"sv);
	check("made", fs::make_directory(made) && is_empty_directory(made));
	check("made again: refused", !fs::make_directory(made));
	const auto file = in(base, "mkfile"sv);
	check("over a file: refused", fs::create(file) && !fs::make_directory(file));
	check("through a file: refused", !fs::make_directory(file + "/x"));
	check("a missing parent: refused", !fs::make_directory(in(base, "nodir/x"sv)));
	check("an empty name: refused", !fs::make_directory(in(base, ""sv)));
	const auto inside = made + "/a.txt";
	check("a file in it", fs::create(inside) && write_text(inside, 0, "in a new directory\n"sv) == 19
		&& reads_as(inside, "in a new directory\n"sv) && entry_is(made, 0, "a.txt"sv, fs::Type::REGULAR));
}

// FAT and ext4: deeper, long names, growing; on FAT without regard to case
void test_deeper_directories(const std::string_view base, const bool is_fat)
{
	const auto name = [is_fat](const std::string_view on_fat, const std::string_view otherwise) { return is_fat ? on_fat : otherwise; };
	const auto made = in(base, "mkdir.tst"sv);
	const auto sub = made + "/sub";
	check("nested", fs::make_directory(sub) && is_empty_directory(sub) && fs::create(sub + "/deep.txt")
		&& fs::exists(in(base, name("MKDIR.TST/SUB/DEEP.TXT"sv, "mkdir.tst/sub/deep.txt"sv))));
	const auto long_name = in(base, "A new directory with a long name"sv);
	check("a long name", fs::make_directory(long_name) && is_empty_directory(in(base, name("a NEW directory WITH a long NAME"sv, "A new directory with a long name"sv)))
		&& fs::create(long_name + "/x.txt") && fs::exists(long_name + "/x.txt"));
	// long names take 3 slots each: 40 of them fill more than a cluster
	// of 2KB (64 slots) or of 512 bytes (16)
	bool all_made = true;
	for (std::uint32_t i = 0; i < 40; ++i) {
		all_made = all_made && fs::create(sub + "/file number " + std::to_string(i) + ".txt");
	}
	std::uint32_t listed = 0;
	fs::Entry entry;
	std::string entry_name;
	while (fs::entry(sub, listed, entry, entry_name)) {
		++listed;
	}
	check("it grows past its first cluster", all_made && listed == 41
		&& fs::exists(sub + std::string{name("/FILE NUMBER 39.TXT"sv, "/file number 39.txt"sv)}) && fs::exists(sub + "/deep.txt"));
	bool is_listed = false;
	for (std::uint32_t i = 0; fs::entry(base, i, entry, entry_name); ++i) {
		is_listed = is_listed || (entry_name == "A new directory with a long name"sv
			&& entry.type == fs::Type::DIRECTORY);
	}
	check("the parent lists the long name", is_listed);
	check("removed with a file in it: refused", !fs::remove(long_name) && fs::exists(long_name + "/x.txt"));
	check("removed once empty (rmdir)", fs::remove(long_name + "/x.txt") && fs::remove(long_name) && !fs::exists(long_name));
}

// The QOS format: directories hang off the root only
void test_qos_directories()
{
	check("not under a directory", !fs::make_directory("mkdir.tst/sub"sv));
	check("a directory not removed, also empty", fs::make_directory("rmdir.tst"sv) && !fs::remove("rmdir.tst"sv)
		&& fs::exists("rmdir.tst"sv));
	check("a name of 15 characters: refused", !fs::make_directory("fifteen.charact"sv));
	check("14 characters", fs::make_directory("fourteen.chars"sv) && is_empty_directory("fourteen.chars"sv));
	bool is_listed = false;
	fs::Entry entry;
	std::string entry_name;
	for (std::uint32_t i = 0; fs::entry(""sv, i, entry, entry_name); ++i) {
		is_listed = is_listed || (entry_name == "mkdir.tst"sv
			&& entry.type == fs::Type::DIRECTORY);
	}
	check("the root lists it", is_listed);
}

int directories_test(const std::string_view base)
{
	fs::Space space;
	if (!fs::space(base, space)) {
		qos::runtime::println(qos::runtime::stream::err(), "fattest: no volume at '{}'", base);
		return -1;
	}
	test_making_directories(base);
	if (space.kind == fs::VolumeKind::QOS) {
		test_qos_directories();
	} else {
		test_deeper_directories(base, space.kind != fs::VolumeKind::EXT4);
	}
	qos::runtime::println("fattest directories {}: {} checks, {} failed", base, checks, failures);
	return static_cast<int>(failures);
}

} // namespace fattest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (!arguments.empty() && arguments[0] == "directories"sv && arguments.size() <= 2) {
		return fattest::detail::directories_test(arguments.size() == 2 ? arguments[1] : ""sv);
	}
	if (arguments.size() == 2 && arguments[0] == "big"sv) {
		return fattest::detail::big_test(arguments[1]);
	}
	if (arguments.size() == 2 && arguments[0] == "fill"sv) {
		return fattest::detail::fill_test(arguments[1]);
	}
	if (arguments.size() == 3 && arguments[0] == "grow"sv) {
		std::uint32_t mark = 0;
		if (!fattest::detail::parse(arguments[2], mark)) {
			qos::runtime::println(qos::runtime::stream::err(), "usage: fattest [grow FILE MARK]");
			return -1;
		}
		fattest::detail::check("grow: the file there", fs::exists(arguments[1]) || fs::create(arguments[1]));
		fattest::detail::check("grow: written", fattest::detail::write_pattern(arguments[1], 0,
			fattest::detail::GROW_SIZE, fattest::detail::GROW_PIECE, mark));
		fattest::detail::check("grow: read back", fattest::detail::holds_pattern(arguments[1],
			fattest::detail::GROW_SIZE, mark));
		qos::runtime::println("fattest grow {}: {} checks, {} failed", arguments[1], fattest::detail::checks,
			fattest::detail::failures);
		return static_cast<int>(fattest::detail::failures);
	}
	fattest::detail::test_pattern();
	fattest::detail::test_names();
	fattest::detail::test_directories();
	fattest::detail::test_missing();
	fattest::detail::test_writing();
	fattest::detail::test_create_remove();
	fattest::detail::test_rename();
	fattest::detail::test_executable();
	qos::runtime::println("fattest: {} checks, {} failed", fattest::detail::checks, fattest::detail::failures);
	return static_cast<int>(fattest::detail::failures);
}
