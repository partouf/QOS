// tmptest [plain|keep]: the memory layer of the module fs as /tmp
// (Docs/FsLayers.md). Without arguments, through POSIX (which mounts
// tmp at its first path call) and through fs directly: writes, reads,
// sizes, lists, renames and removes files in /tmp, checks the root lists
// tmp, a second mount of the same layer is refused, and a write past
// fs::MEMORY_LIMIT stops at it; exits with the number of checks that
// failed. "plain": mounts nothing, and checks that tmp isn't there (another
// program's /tmp is not this one's). "keep": leaves a file in /tmp, for
// the serial log to show its mount forgotten when it ends.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <string>
#include <string_view>
#include <vector>

namespace tmptest::detail {

using namespace std::literals;

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

bool write_file(const char *path, const std::string_view text)
{
	FILE *file = fopen(path, "w");
	if (file == nullptr) {
		return false;
	}
	const bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
	return fclose(file) == 0 && written;
}

std::string read_file(const char *path)
{
	std::string text;
	FILE *file = fopen(path, "r");
	if (file == nullptr) {
		return "(none)";
	}
	char buffer[64];
	for (std::size_t got; (got = fread(buffer, 1, sizeof buffer, file)) != 0;) {
		text.append(buffer, got);
	}
	fclose(file);
	return text;
}

// The names in a directory, through opendir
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

void run_checks()
{
	check("write /tmp/notes.txt", write_file("/tmp/notes.txt", "first line\nsecond line\n"));
	check("read it back", read_file("/tmp/notes.txt") == "first line\nsecond line\n");
	struct stat status{};
	check("stat gives its size", stat("/tmp/notes.txt", &status) == 0 && status.st_size == 23);
	char through_fs[32] = {};
	check("fs::read sees the same file", fs::read("tmp/notes.txt", 0, through_fs) == 23
		&& std::string_view{through_fs, 23} == "first line\nsecond line\n");
	check("appending grows it", fs::write("tmp/notes.txt", 23, "third\n"sv) == 6 && fs::size("tmp/notes.txt") == 29);
	check("a write past its end is refused", fs::write("tmp/notes.txt", 100, "x"sv) == fs::NO_SIZE);
	check("/tmp lists it", names_in("/tmp") == std::vector<std::string>{"notes.txt"});
	const auto root = names_in("/");
	check("the root lists tmp", std::ranges::find(root, "tmp"s) != root.end());
	fs::Entry entry;
	check("tmp is a directory", fs::status("tmp", entry) && entry.type == fs::Type::DIRECTORY);
	check("a long name", write_file("/tmp/a name longer than the disk's twelve characters", "x"));
	check("rename within /tmp", rename("/tmp/notes.txt", "/tmp/moved.txt") == 0
		&& !fs::exists("tmp/notes.txt") && fs::size("tmp/moved.txt") == 29);
	check("no rename from /tmp to the disk", !fs::rename("tmp/moved.txt", "etc/moved.txt"));
	errno = 0;
	check("nor with rename: EXDEV", rename("/tmp/moved.txt", "/etc/moved.txt") == -1 && errno == EXDEV);
	errno = 0;
	check("into a directory that isn't there: ENOENT", rename("/tmp/moved.txt", "/nosuch/moved.txt") == -1 && errno == ENOENT);
	check("remove", remove("/tmp/moved.txt") == 0 && remove("/tmp/a name longer than the disk's twelve characters") == 0
		&& names_in("/tmp").empty());
	check("not into a directory that isn't there", !fs::create("tmp/sub/file"));
	check("the same layer twice is refused", !fs::mount("other", fs::Layer::MEMORY));

	const std::string block(64 * 1024, 'm');
	check("create a big file", fs::create("tmp/big"));
	std::uint32_t total = 0;
	for (std::uint32_t written; (written = fs::write("tmp/big", total, block)) != 0 && written != fs::NO_SIZE;) {
		total += written;
	}
	check("writing stops at fs::MEMORY_LIMIT", total == fs::MEMORY_LIMIT);
	check("unmount drops it all", fs::unmount("tmp") && !fs::exists("tmp"));
	check("mount again: empty", fs::mount("tmp", fs::Layer::MEMORY) && !fs::exists("tmp/big"));
}

} // namespace tmptest::detail

int main()
{
	namespace detail = tmptest::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1 && arguments[0] == "plain") {
		detail::check("without a mount, no tmp", !fs::exists("tmp") && !fs::create("tmp/x"));
	} else if (arguments.size() == 1 && arguments[0] == "keep") {
		detail::check("a file left in /tmp", detail::write_file("/tmp/left.txt", "left behind"));
	} else if (arguments.empty()) {
		detail::run_checks();
	} else {
		qos::runtime::println("usage: tmptest [plain|keep]");
		return 255;
	}
	qos::runtime::println("tmptest: {} failed", detail::failures);
	return detail::failures;
}
