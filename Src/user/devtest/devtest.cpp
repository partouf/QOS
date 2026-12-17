// devtest: /dev, the module fs's device layer (Docs/FsLayers.md), which
// libposix mounts at dev. Checks /dev/null (reads nothing, takes every
// write, also through stdio), /dev/zero (zeroes), /dev/urandom and
// /dev/random (random bytes: two reads differ; on a processor without
// RDRAND and RDSEED the read fails, which is reported, not counted),
// stat (character devices), the listing of /dev, that nothing can be made
// there, the same through fs directly, and getentropy (the same source:
// QKernel's module randomness); exits with the number of checks that
// failed.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace devtest::detail {

using namespace std::literals;

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

std::vector<std::string> names_in(const char *path)
{
	std::vector<std::string> names;
	DIR *directory = opendir(path);
	if (directory == nullptr) {
		return names;
	}
	while (const dirent *entry = readdir(directory)) {
		names.emplace_back(entry->d_name);
	}
	closedir(directory);
	return names;
}

// Two reads of 64 bytes from a random device: whether both worked and differ
void check_random(const char *path)
{
	std::array<char, 64> first{};
	std::array<char, 64> second{};
	const int fd = open(path, O_RDONLY);
	const bool read_both = fd >= 0 && read(fd, first.data(), first.size()) == 64
		&& read(fd, second.data(), second.size()) == 64;
	if (fd >= 0) {
		close(fd);
	}
	const std::string name = std::string{path} + " gives random bytes";
	if (!read_both && fd >= 0) {
		qos::runtime::println("skip {} (no RDRAND or RDSEED here)", name);
		return;
	}
	check(name, read_both && first != second);
}

} // namespace devtest::detail

int main()
{
	namespace detail = devtest::detail;
	char buffer[100];

	const int null_fd = open("/dev/null", O_RDWR | O_TRUNC);
	detail::check("open /dev/null (O_TRUNC ignored)", null_fd >= 0);
	detail::check("/dev/null reads nothing", read(null_fd, buffer, sizeof buffer) == 0);
	detail::check("/dev/null takes every write", write(null_fd, "goes nowhere", 12) == 12);
	detail::check("seek to its end", lseek(null_fd, 0, SEEK_END) == 0);
	close(null_fd);
	FILE *sink = fopen("/dev/null", "a");
	detail::check("fprintf to /dev/null", sink != nullptr && fprintf(sink, "%d lines\n", 42) == 9 && fclose(sink) == 0);

	std::fill(std::begin(buffer), std::end(buffer), 'x');
	FILE *zero = fopen("/dev/zero", "r");
	detail::check("/dev/zero reads zeroes", zero != nullptr && fread(buffer, 1, sizeof buffer, zero) == sizeof buffer
		&& std::ranges::all_of(buffer, [](const char c) { return c == 0; }));
	if (zero != nullptr) {
		fclose(zero);
	}
	detail::check_random("/dev/urandom");
	detail::check_random("/dev/random");

	struct stat status{};
	detail::check("stat: a character device, size 0", stat("/dev/zero", &status) == 0 && S_ISCHR(status.st_mode)
		&& status.st_size == 0);
	constexpr std::array FIRST{"null", "zero", "urandom", "random"};	// then what modules add (fs::add_device)
	const auto names = detail::names_in("/dev");
	detail::check("/dev lists null, zero, urandom, random first",
		names.size() >= FIRST.size() && std::equal(FIRST.begin(), FIRST.end(), names.begin()));
	detail::check("nothing can be made in /dev", fopen("/dev/new", "w") == nullptr && unlink("/dev/null") == -1);
	fs::Entry entry;
	detail::check("through fs: a device, no size", fs::status("dev/null", entry) && entry.type == fs::Type::DEVICE
		&& fs::size("dev/null") == fs::NO_SIZE && fs::read("dev/zero", 1000, buffer) == sizeof buffer);

	std::array<char, 32> first{};
	std::array<char, 32> second{};
	detail::check("getentropy: two calls differ", getentropy(first.data(), first.size()) == 0
		&& getentropy(second.data(), second.size()) == 0 && first != second);
	char too_much[257];
	detail::check("getentropy: more than 256 bytes is EINVAL", getentropy(too_much, sizeof too_much) == -1 && errno == EINVAL);

	qos::runtime::println("devtest: {} failed", detail::failures);
	return detail::failures;
}
