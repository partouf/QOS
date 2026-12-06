// fstest: tests fs::write on etc/fstest.dat (Src/fstest.dat: 600 bytes, 30
// lines "fstest data line NN", 2 sectors: past 1024 bytes it moves to a
// bigger run, up to 65535 bytes). Keeps its own copy of what the file
// should hold and compares the whole file and its size after every write.
// Then fs::create and fs::remove. Prints every check that fails and a
// summary; exits with the number of failures.
//
// Needs the disk (run.sh --ide; booted from a floppy, the files are the
// read-only boot files) and a fresh image (./compile.sh): it changes the
// file for good, so a second run finds it already written.
#include "qos/modules/fs.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>

using namespace std::literals;

namespace fstest::detail {

constexpr std::string_view PATH = "etc/fstest.dat";
constexpr std::uint32_t SECTORS_SIZE = 1024;	// the 2 sectors it has at first
constexpr std::uint32_t MAX_SIZE = 65535;	// what a QOS file can hold

std::uint32_t checks;
std::uint32_t failures;
char expected[MAX_SIZE];	// what the file should hold
std::uint32_t expected_size;

void check(const std::string_view what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		// one write: err() isn't buffered, and other programs print meanwhile
		constexpr auto PREFIX = "fstest FAIL: "sv;
		char line[128];
		std::uint32_t length = 0;
		for (const auto text : {PREFIX, what.substr(0, sizeof(line) - PREFIX.size() - 1)}) {
			for (const char c : text) {
				line[length++] = c;
			}
		}
		line[length++] = '\n';
		qos::user::stream::err().write(std::string_view{line, length});
	}
}

void print_hex_byte(const std::uint32_t value)
{
	char text[2];
	constexpr char DIGITS[] = "0123456789ABCDEF";
	text[0] = DIGITS[(value >> 4) & 0xF];
	text[1] = DIGITS[value & 0xF];
	qos::user::stream::out().write(std::string_view{text, sizeof(text)});
}

// The whole file is what expected says
bool file_matches()
{
	static char actual[MAX_SIZE + 16];
	const auto count = fs::read(PATH, 0, actual);
	if (count != expected_size || fs::size(PATH) != expected_size) {
		return false;
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		if (actual[i] != expected[i]) {
			return false;
		}
	}
	return true;
}

// Write data at offset; fs::write should write expected_written bytes
void write_check(const std::string_view what, const std::uint32_t offset, const std::string_view data,
	const std::uint32_t expected_written)
{
	const auto written = fs::write(PATH, offset, std::span<const char>{data.data(), data.size()});
	for (std::uint32_t i = 0; i < expected_written; ++i) {
		expected[offset + i] = data[i];
	}
	if (offset + expected_written > expected_size) {
		expected_size = offset + expected_written;
	}
	check(what, written == expected_written && file_matches());
}

// size bytes of letters from first on (a buffer of its own: up to 60000)
const char *lots(const std::uint32_t size, const char first)
{
	static char text[60000];
	for (std::uint32_t i = 0; i < size && i < sizeof(text); ++i) {
		text[i] = static_cast<char>(first + i % 26 > 'z' ? first + i % 26 - 26 : first + i % 26);
	}
	return text;
}

bool reads_as(const std::string_view path, const std::string_view text)
{
	static char actual[256];
	const auto count = fs::read(path, 0, actual);
	return count == text.size() && std::string_view{actual, count} == text;
}

void test_create_remove()
{
	check("create etc/new.txt"sv, fs::create("etc/new.txt"sv) && fs::size("etc/new.txt"sv) == 0);
	fs::Entry entry;
	check("not executable"sv, fs::status("etc/new.txt"sv, entry) && (entry.flags & fs::EXECUTABLE) == 0);
	check("write and read it"sv, fs::write("etc/new.txt"sv, 0, std::span<const char>{"made by QOS\n", 12}) == 12
		&& reads_as("etc/new.txt"sv, "made by QOS\n"sv));
	check("grow it past its sector (it moves)"sv,
		fs::write("etc/new.txt"sv, 12, std::span<const char>{lots(2000, 'a'), 2000}) == 2000 && fs::size("etc/new.txt"sv) == 2012);
	check("create it again: refused"sv, !fs::create("etc/new.txt"sv));
	check("12 characters"sv, fs::create("twelve_chars"sv) && fs::exists("twelve_chars"sv));
	check("13 characters: refused"sv, !fs::create("thirteen_char"sv));
	check("an empty name: refused"sv, !fs::create("etc/"sv) && !fs::create(""sv));
	check("a directory's name in the root: refused"sv, !fs::create("bin"sv));
	check("a missing directory: refused"sv, !fs::create("none/x"sv));
	check("a core file's name: refused"sv, !fs::create("QKernel"sv));

	// etc holds 7 files now (motd.txt, fstest.dat, primes1-4.txt, new.txt): 18 more fill it
	bool created = true;
	char name[] = "etc/fill_AA";
	for (std::uint32_t i = 0; i < 18 && created; ++i) {
		name[9] = static_cast<char>('A' + i / 26);
		name[10] = static_cast<char>('A' + i % 26);
		created = fs::create(std::string_view{name, sizeof(name) - 1});
	}
	check("fill etc to 25 files"sv, created);
	check("a 26th: refused (full)"sv, !fs::create("etc/one_more"sv));
	bool removed = true;
	for (std::uint32_t i = 0; i < 18 && removed; ++i) {
		name[9] = static_cast<char>('A' + i / 26);
		name[10] = static_cast<char>('A' + i % 26);
		removed = fs::remove(std::string_view{name, sizeof(name) - 1});
	}
	check("remove them again"sv, removed && fs::create("etc/one_more"sv) && fs::remove("etc/one_more"sv));

	check("remove etc/new.txt"sv, fs::remove("etc/new.txt"sv) && !fs::exists("etc/new.txt"sv));
	check("remove it again: refused"sv, !fs::remove("etc/new.txt"sv));
	check("remove a core file: refused"sv, !fs::remove("QKernel"sv) && fs::exists("QKernel"sv));
	check("remove a directory: refused"sv, !fs::remove("bin"sv) && fs::exists("bin/ls"sv));
	check("the files after it in etc still there"sv, fs::size("etc/motd.txt"sv) == 152 && fs::size("etc/primes4.txt"sv) == 1);
	check("remove twelve_chars"sv, fs::remove("twelve_chars"sv));
}

} // namespace fstest::detail

using namespace fstest::detail;

int main()
{
	// The file as compile.sh put it there
	for (std::uint32_t line = 0; line < 30; ++line) {
		const char text[] = {'f', 's', 't', 'e', 's', 't', ' ', 'd', 'a', 't', 'a', ' ', 'l', 'i', 'n', 'e', ' ',
			static_cast<char>('0' + line / 10), static_cast<char>('0' + line % 10), '\n'};
		for (std::uint32_t i = 0; i < sizeof(text); ++i) {
			expected[line * sizeof(text) + i] = text[i];
		}
	}
	expected_size = 600;
	check("fresh file (run on a fresh image, with --ide)"sv, file_matches());

	write_check("start of the file"sv, 0, "HELLO"sv, 5);
	write_check("across the sector boundary"sv, 510, "ABCD"sv, 4);
	check("past the size: refused"sv, fs::write(PATH, 601, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	write_check("grow at the end"sv, 600, "0123456789"sv, 10);

	static char sector[512];
	for (auto &c : sector) {
		c = 'Z';
	}
	write_check("a whole sector, growing to 1024"sv, 512, std::string_view{sector, sizeof(sector)}, 512);
	write_check("both sectors at once"sv, 0, std::string_view{lots(SECTORS_SIZE, 'a'), SECTORS_SIZE}, SECTORS_SIZE);
	write_check("past its 2 sectors: it moves"sv, 1020, "abcdefghij"sv, 10);
	write_check("much further: it moves again"sv, 1030, std::string_view{lots(9000, 'm'), 9000}, 9000);
	write_check("up to the limit: cut off at 65535"sv, 10030, std::string_view{lots(60000, 'z'), 60000}, MAX_SIZE - 10030);
	write_check("nothing past 65535"sv, MAX_SIZE, "x"sv, 0);
	write_check("overwrite after the moves"sv, 5, "moved"sv, 5);

	check("core file refused"sv, fs::write("QKernel"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("directory refused"sv, fs::write("bin"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("missing file refused"sv, fs::write("etc/none"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("missing directory refused"sv, fs::write("none/x"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("other files unchanged"sv, fs::size("etc/motd.txt"sv) == 152);

	test_create_remove();

	qos::user::stream::out().write("fstest: 0x"sv);
	print_hex_byte(checks);
	qos::user::stream::out().write(" checks, 0x"sv);
	print_hex_byte(failures);
	qos::user::stream::out().write(" failed\n"sv);
	return static_cast<int>(failures);
}
