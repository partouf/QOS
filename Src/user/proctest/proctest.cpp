// proctest: /proc/self, the module fs's program layer (Docs/FsLayers.md),
// which libposix mounts at proc: proc/self/exe is a link to the program's
// file. Checks readlink, lstat (the link) and stat and fopen (followed),
// readlink on the disk (no links: EINVAL) and on nothing (ENOENT), the
// listings of /proc and /proc/self, and the same through fs directly;
// exits with the number of checks that failed.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <string_view>
#include <vector>

namespace proctest::detail {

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

} // namespace proctest::detail

int main()
{
	namespace detail = proctest::detail;
	const std::string own_path = "/" + std::string{qos::runtime::program_name()};

	char target[64] = {};
	const auto length = readlink("/proc/self/exe", target, sizeof target);
	detail::check("readlink /proc/self/exe gives the program's path",
		length > 0 && std::string_view{target, static_cast<std::size_t>(length)} == own_path);
	detail::check("readlink cuts at the buffer's size", readlink("/proc/self/exe", target, 3) == 3);

	struct stat link_status{};
	detail::check("lstat sees a link, the target's length as its size", lstat("/proc/self/exe", &link_status) == 0
		&& S_ISLNK(link_status.st_mode) && link_status.st_size == static_cast<off_t>(own_path.size()));
	struct stat file_status{};
	detail::check("stat follows it to the program's file", stat("/proc/self/exe", &file_status) == 0
		&& S_ISREG(file_status.st_mode) && static_cast<std::uint64_t>(file_status.st_size) == fs::size(qos::runtime::program_name()));

	char magic[4] = {};
	FILE *file = fopen("/proc/self/exe", "r");
	detail::check("fopen follows it: the program's ELF header",
		file != nullptr && fread(magic, 1, sizeof magic, file) == 4 && std::string_view{magic, 4} == "\177ELF");
	if (file != nullptr) {
		fclose(file);
	}

	errno = 0;
	detail::check("readlink on a disk file: EINVAL (the disk has no links)",
		readlink("/etc/motd.txt", target, sizeof target) == -1 && errno == EINVAL);
	errno = 0;
	detail::check("readlink on nothing: ENOENT", readlink("/proc/self/nothing", target, sizeof target) == -1
		&& errno == ENOENT);

	detail::check("/proc lists self", detail::names_in("/proc") == std::vector<std::string>{"self"});
	detail::check("/proc/self lists exe", detail::names_in("/proc/self") == std::vector<std::string>{"exe"});
	char through_fs[64] = {};
	fs::Entry entry;
	detail::check("through fs: a link and its target", fs::status("proc/self/exe", entry) && entry.type == fs::Type::LINK
		&& fs::target("proc/self/exe", through_fs) == own_path.size() && std::string_view{through_fs, own_path.size()} == own_path);
	detail::check("fs doesn't follow links: no data, no size", fs::read("proc/self/exe", 0, through_fs) == fs::FAILED
		&& fs::size("proc/self/exe") == fs::NO_SIZE);
	detail::check("nothing can be made in /proc", fopen("/proc/self/new", "w") == nullptr);

	qos::runtime::println("proctest: {} failed", detail::failures);
	return detail::failures;
}
