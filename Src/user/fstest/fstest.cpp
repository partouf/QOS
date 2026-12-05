// fstest: tests fs::write on etc/fstest.dat (Src/fstest.dat: 600 bytes, 30
// lines "fstest data line NN", 2 sectors, so it can grow to 1024 bytes).
// Keeps its own copy of what the file should hold and compares the whole
// file and its size after every write. Prints every check that fails and a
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
constexpr std::uint32_t CAPACITY = 1024;	// 2 sectors

std::uint32_t checks;
std::uint32_t failures;
char expected[CAPACITY];	// what the file should hold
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
	char actual[CAPACITY + 16];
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
	write_check("cut off at the end of the last sector"sv, 1020, "abcdefghij"sv, 4);
	write_check("nothing past the last sector"sv, 1024, "x"sv, 0);

	static char both[CAPACITY];
	for (std::uint32_t i = 0; i < CAPACITY; ++i) {
		both[i] = static_cast<char>('a' + i % 26);
	}
	write_check("both sectors at once"sv, 0, std::string_view{both, sizeof(both)}, CAPACITY);

	check("core file refused"sv, fs::write("QKernel"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("directory refused"sv, fs::write("bin"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("missing file refused"sv, fs::write("etc/none"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("missing directory refused"sv, fs::write("none/x"sv, 0, std::span<const char>{"x", 1}) == fs::NO_SIZE);
	check("other files unchanged"sv, fs::size("etc/motd.txt"sv) == 152);

	qos::user::stream::out().write("fstest: 0x"sv);
	print_hex_byte(checks);
	qos::user::stream::out().write(" checks, 0x"sv);
	print_hex_byte(failures);
	qos::user::stream::out().write(" failed\n"sv);
	return static_cast<int>(failures);
}
