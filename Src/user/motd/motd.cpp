// motd: print the message of the day, the text file etc/motd.txt, then
// update it: its last line counts how often motd has run ("bin/motd has run
// 001 times"). The first run appends that line, later runs overwrite its
// number in place (same length, so the file doesn't keep growing). Then it
// reads the file back from the disk and prints it again, so the change is
// visible in the same run, and the next run starts from it.
//
// Reads with fs::read in 512-byte pieces, writes with fs::write. When the
// file isn't the program's to change (a program of a clearance below its
// owner's, as sbin/sshd's commands, Docs/FileSys.txt) it only prints it,
// with no counter and no message (and still exits with 0). Exits with 0, or 1 if there is no etc/motd.txt or no room
// for the counter line.
#include "qos/modules/fs.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace motd::detail {

constexpr std::string_view PATH = "etc/motd.txt";
// The counter line: "bin/motd has run 001 times\n"
constexpr std::string_view COUNTER_PREFIX = "bin/motd has run ";
constexpr std::uint32_t COUNTER_DIGITS = 3;
constexpr std::string_view COUNTER_SUFFIX = " times\n";
constexpr std::uint32_t COUNTER_LINE_LENGTH = COUNTER_PREFIX.size() + COUNTER_DIGITS + COUNTER_SUFFIX.size();
constexpr std::uint32_t TEXT_CAPACITY = 4096;

char file_text[TEXT_CAPACITY];

// The whole file into file_text; its size, FAILED if there is none
std::uint32_t read_file()
{
	std::uint32_t size = 0;
	for (;;) {
		const auto count = fs::read(PATH, size,
			std::span<char>{file_text + size, 512 < TEXT_CAPACITY - size ? 512 : TEXT_CAPACITY - size});
		if (count == fs::FAILED) {
			return fs::FAILED;
		}
		if (count == 0) {
			return size;
		}
		size += count;
	}
}

} // namespace motd::detail

using namespace motd::detail;

int main()
{
	const auto size = read_file();
	if (size == fs::FAILED) {
		qos::runtime::stream::err().write("motd: no etc/motd.txt\n"sv);
		return 1;
	}
	const std::string_view old_text{file_text, size};
	qos::runtime::stream::out().write(old_text);

	// The counter line: the last line, if it is ours; otherwise a new one
	// after the text
	std::uint32_t line_offset = size;
	bool needs_newline = false;	// the text doesn't end with one
	std::uint32_t runs = 0;
	const auto tail = size >= COUNTER_LINE_LENGTH ? old_text.substr(size - COUNTER_LINE_LENGTH) : std::string_view{};
	if (tail.starts_with(COUNTER_PREFIX) && tail.ends_with(COUNTER_SUFFIX)) {
		line_offset = size - COUNTER_LINE_LENGTH;
		for (std::uint32_t i = 0; i < COUNTER_DIGITS; ++i) {
			runs = runs * 10 + static_cast<std::uint32_t>(tail[COUNTER_PREFIX.size() + i] - '0');
		}
	} else {
		needs_newline = size > 0 && file_text[size - 1] != '\n';
	}
	runs = runs < 999 ? runs + 1 : 999;

	char line[1 + COUNTER_LINE_LENGTH];
	std::uint32_t length = 0;
	if (needs_newline) {
		line[length++] = '\n';
	}
	for (const char c : COUNTER_PREFIX) {
		line[length++] = c;
	}
	line[length++] = static_cast<char>('0' + runs / 100);
	line[length++] = static_cast<char>('0' + runs / 10 % 10);
	line[length++] = static_cast<char>('0' + runs % 10);
	for (const char c : COUNTER_SUFFIX) {
		line[length++] = c;
	}

	const auto written = fs::write(PATH, line_offset, std::span<const char>{line, length});
	if (written == fs::FAILED) {
		return 0;	// not this program's to change (its clearance, fs.h): only shown
	}
	int exit_code = 0;
	if (written != length) {
		qos::runtime::stream::err().write("motd: no room for the counter line\n"sv);
		exit_code = 1;
	}

	// Read back from the disk, not from what was just written
	const auto new_size = read_file();
	qos::runtime::stream::out().write("motd: etc/motd.txt is now:\n"sv);
	if (new_size != fs::FAILED) {
		qos::runtime::stream::out().write(std::string_view{file_text, new_size});
	}
	return new_size == fs::FAILED ? 1 : exit_code;
}
