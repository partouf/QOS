// motd: print the message of the day, the text file etc/motd.txt, then
// update it: its last line counts how often motd has run ("bin/motd has run
// 001 times"). The first run appends that line, later runs overwrite its
// number in place (same length, so the file doesn't keep growing). Then it
// reads the file back from the disk and prints it again, so the change is
// visible in the same run, and the next run starts from it.
//
// Reads with fs::read in 512-byte pieces, writes with fs::write. Booted
// from a floppy the files are read-only: then it only prints (and still
// exits with 0). Exits with 0, or 1 if there is no etc/motd.txt or no room
// for the counter line.
#include "qos/modules/fs.h"
#include "qos/user/stream.h"
#include "qos/user/user.h"

#include <cstdint>
#include <span>
#include <string_view>

using namespace std::literals;

namespace motd::detail {

constexpr std::string_view PATH = "etc/motd.txt";
constexpr std::string_view COUNTER = "bin/motd has run ";	// then 3 digits, " times\n"
constexpr std::uint32_t COUNTER_LENGTH = 27;			// the whole line
constexpr std::uint32_t MAX_SIZE = 4096;

char text[MAX_SIZE];

// The whole file into text; its size, NO_SIZE if there is none
std::uint32_t read_file()
{
	std::uint32_t size = 0;
	for (;;) {
		const auto count = fs::read(PATH, size, std::span<char>{text + size, 512 < MAX_SIZE - size ? 512 : MAX_SIZE - size});
		if (count == fs::NO_SIZE) {
			return fs::NO_SIZE;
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
	if (size == fs::NO_SIZE) {
		qos::user::stream::err().write("motd: no etc/motd.txt\n"sv);
		return 1;
	}
	const std::string_view old_text{text, size};
	qos::user::stream::out().write(old_text);

	// The counter line: the last line, if it is ours; otherwise a new one
	// after the text (which ends with a newline)
	std::uint32_t at = size;
	std::uint32_t runs = 0;
	const auto tail = size >= COUNTER_LENGTH ? old_text.substr(size - COUNTER_LENGTH) : std::string_view{};
	if (tail.starts_with(COUNTER) && tail.ends_with(" times\n"sv)) {
		at = size - COUNTER_LENGTH;
		for (std::uint32_t i = 0; i < 3; ++i) {
			runs = runs * 10 + static_cast<std::uint32_t>(tail[COUNTER.size() + i] - '0');
		}
	} else if (size > 0 && text[size - 1] != '\n') {
		at = size + 1;	// the newline goes in front of the line
	}
	runs = runs < 999 ? runs + 1 : 999;

	char line[1 + COUNTER_LENGTH];
	std::uint32_t length = 0;
	if (at == size + 1) {
		line[length++] = '\n';
		at = size;
	}
	for (const char c : COUNTER) {
		line[length++] = c;
	}
	line[length++] = static_cast<char>('0' + runs / 100);
	line[length++] = static_cast<char>('0' + runs / 10 % 10);
	line[length++] = static_cast<char>('0' + runs % 10);
	for (const char c : " times\n"sv) {
		line[length++] = c;
	}

	const auto written = fs::write(PATH, at, std::span<const char>{line, length});
	if (written == fs::NO_SIZE) {
		qos::user::stream::err().write("motd: etc/motd.txt is read-only here (no disk)\n"sv);
		return 0;
	}
	int result = 0;
	if (written != length) {
		qos::user::stream::err().write("motd: no room for the counter line\n"sv);
		result = 1;
	}

	// Read back from the disk, not from what was just written
	const auto new_size = read_file();
	qos::user::stream::out().write("motd: etc/motd.txt is now:\n"sv);
	if (new_size != fs::NO_SIZE) {
		qos::user::stream::out().write(std::string_view{text, new_size});
	}
	return new_size == fs::NO_SIZE ? 1 : result;
}
