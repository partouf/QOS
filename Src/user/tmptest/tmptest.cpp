// tmptest [plain|keep|fill|churn]: the memory layer of the module fs as /tmp
// (Docs/FsLayers.md). Without arguments, through POSIX (which mounts
// tmp at its first path call) and through fs directly: writes, reads,
// sizes, lists, renames and removes files in /tmp, checks the root lists
// tmp, a second mount of the same layer is refused; then the files'
// blocks of pages (qos/modules/memory.h): a 64MB file written and read
// back, many files, truncate and remove give the frames back, a write past
// the DATA limit stops there (ENOSPC) and the heap can't grow past it
// either, a copy (fork) shares /tmp, a program that ends with files in its
// /tmp gives every frame back, as one ended (END) while it writes there, a
// program copied into /tmp runs; exits with
// the number of checks that failed. "plain": mounts nothing, and checks
// that tmp isn't there (another program's /tmp is not this one's). "keep":
// leaves a file in /tmp, for the serial log to show its mount forgotten
// when it ends. "fill": leaves FILL_BYTES in files in /tmp, and ends.
// "churn": writes, cuts and removes files in /tmp until it is ended.
#include "qos/modules/fs.h"
#include "qos/modules/memory.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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
	check("a write past its end is refused", fs::write("tmp/notes.txt", 100, "x"sv) == fs::FAILED);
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

	check("unmount drops it all", fs::unmount("tmp") && !fs::exists("tmp"));
	check("mount again: empty", fs::mount("tmp", fs::Layer::MEMORY) && !fs::exists("tmp/notes.txt"));
}

constexpr std::uint32_t PAGE = memory::PAGE_SIZE;
constexpr std::uint32_t CHUNK = 64 * 1024;
constexpr std::uint32_t BIG_BYTES = 64 * 1024 * 1024;
constexpr std::uint32_t BIG_PAGES = BIG_BYTES / PAGE;
constexpr std::uint32_t MANY = 300;
constexpr std::uint32_t MANY_BYTES = 10000;	// 3 pages each
constexpr std::uint32_t FILL_BYTES = 8 * 1024 * 1024;
constexpr std::uint32_t SLACK = 64;	// frames other programs may take or give meanwhile
constexpr std::uint64_t SMALL_LIMIT = 4 * 1024 * 1024;

std::uint32_t chunk[CHUNK / sizeof(std::uint32_t)];	// not on the heap: it would take frames

// The word at byte offset of the pattern
std::uint32_t pattern_at(const std::uint32_t offset)
{
	return offset * 2654435761u ^ 0x7E57F11Eu;
}

void fill_chunk(const std::uint32_t offset)
{
	for (std::uint32_t i = 0; i < CHUNK / sizeof(std::uint32_t); ++i) {
		chunk[i] = pattern_at(offset + i * static_cast<std::uint32_t>(sizeof(std::uint32_t)));
	}
}

std::span<const char> chunk_bytes(const std::uint32_t size = CHUNK)
{
	return {reinterpret_cast<const char *>(chunk), size};
}

// Free frames once they stop changing (other programs loading, the disk
// cache), at most 2 s
std::uint32_t settled_frames()
{
	auto then = memory::free_frames();
	for (std::uint32_t look = 0; look < 20; ++look) {
		qos::runtime::rest(100000);
		const auto now = memory::free_frames();
		if (now == then) {
			break;
		}
		then = now;
	}
	return then;
}

bool is_near(const std::uint32_t a, const std::uint32_t b)
{
	return (a > b ? a - b : b - a) <= SLACK;
}

// The bytes written, CHUNK at a time, until size or a write takes none
std::uint32_t write_pattern(const std::string_view path, const std::uint32_t size)
{
	std::uint32_t total = 0;
	while (total < size) {
		fill_chunk(total);
		const auto written = fs::write(path, total, chunk_bytes(std::min(CHUNK, size - total)));
		if (written == 0 || written == fs::FAILED) {
			break;
		}
		total += written;
	}
	return total;
}

bool has_pattern(const std::string_view path, const std::uint32_t size)
{
	static std::uint32_t expected[CHUNK / sizeof(std::uint32_t)];
	for (std::uint32_t at = 0; at < size; at += CHUNK) {
		const auto part = std::min(CHUNK, size - at);
		if (fs::read(path, at, std::span<char>{reinterpret_cast<char *>(chunk), part}) != part) {
			return false;
		}
		for (std::uint32_t i = 0; i < part / sizeof(std::uint32_t); ++i) {
			expected[i] = pattern_at(at + i * static_cast<std::uint32_t>(sizeof(std::uint32_t)));
		}
		if (memcmp(chunk, expected, part) != 0) {
			return false;
		}
	}
	return true;
}

void check_big_file()
{
	const auto before = settled_frames();
	check("create tmp/big", fs::create("tmp/big"));
	check("write 64MB into it", write_pattern("tmp/big", BIG_BYTES) == BIG_BYTES && fs::size("tmp/big") == BIG_BYTES);
	const auto written = memory::free_frames();
	check("its pages are frames of their own", before - written >= BIG_PAGES && before - written <= BIG_PAGES + SLACK);
	check("read it back", has_pattern("tmp/big", BIG_BYTES));
	fs::Space space{};
	check("space counts it", fs::space("tmp", space) && space.unit == PAGE && space.total - space.free >= BIG_PAGES);
	check("truncate to 5000 bytes", fs::truncate("tmp/big", 5000) && fs::size("tmp/big") == 5000);
	const auto cut = memory::free_frames();
	check("gives all but 2 pages back", is_near(cut - written, BIG_PAGES - 2));
	check("what is kept reads the same", has_pattern("tmp/big", 4096));
	fill_chunk(5000);
	check("grows again", fs::write("tmp/big", 5000, chunk_bytes(3000)) == 3000 && fs::size("tmp/big") == 8000);
	check("remove it", remove("/tmp/big") == 0);
	check("every frame back", is_near(settled_frames(), before));
}

void check_many_files()
{
	const auto before = settled_frames();
	bool is_written = true;
	char name[32];
	for (std::uint32_t i = 0; i < MANY; ++i) {
		snprintf(name, sizeof name, "tmp/many%u", static_cast<unsigned>(i));
		is_written = is_written && fs::create(name) && write_pattern(name, MANY_BYTES) == MANY_BYTES;
	}
	check("300 files of 10000 bytes", is_written);
	const auto written = memory::free_frames();
	check("3 pages each", before - written >= 3 * MANY && before - written <= 3 * MANY + SLACK);
	bool is_same = true;
	for (std::uint32_t i = 0; i < MANY; i += 37) {
		snprintf(name, sizeof name, "tmp/many%u", static_cast<unsigned>(i));
		is_same = is_same && has_pattern(name, MANY_BYTES);
	}
	check("they read back", is_same);
	bool is_removed = true;
	for (std::uint32_t i = 0; i < MANY; ++i) {
		snprintf(name, sizeof name, "tmp/many%u", static_cast<unsigned>(i));
		is_removed = is_removed && fs::remove(name);
	}
	check("removed", is_removed);
	check("their frames back", is_near(settled_frames(), before));
}

void check_limit()
{
	rlimit old{};
	check("getrlimit RLIMIT_DATA", getrlimit(RLIMIT_DATA, &old) == 0);
	const rlimit small{SMALL_LIMIT, old.rlim_max};
	check("lower it to 4MB", setrlimit(RLIMIT_DATA, &small) == 0);
	fs::Space space{};
	const bool has_space = fs::space("tmp", space);
	check("space: what the limit leaves after the heap", has_space && space.free * space.unit < SMALL_LIMIT && space.free > 0);
	const int fd = open("/tmp/full", O_WRONLY | O_CREAT | O_APPEND, 0644);	// before the heap has no room
	const auto total = write_pattern("tmp/full", BIG_BYTES);
	check("writing stops at the limit", total == space.free * space.unit);
	errno = 0;
	check("then write fails: ENOSPC", fd >= 0 && write(fd, "x", 1) == -1 && errno == ENOSPC);
	close(fd);
	void *const block = malloc(2 * 1024 * 1024);
	check("and the heap can't grow past it", block == nullptr);
	free(block);
	check("space: nothing free", fs::space("tmp", space) && space.free == 0);
	check("removed: room again", fs::remove("tmp/full") && fs::space("tmp", space) && space.free > 0);
	check("limit restored", setrlimit(RLIMIT_DATA, &old) == 0);
}

void check_copy()
{
	check("a file before fork", write_file("/tmp/before", "parent"));
	const pid_t child = fork();
	if (child == 0) {
		const bool sees = read_file("/tmp/before") == "parent";
		_exit(sees && write_file("/tmp/fromchild", "child") ? 0 : 1);
	}
	int status = 0;
	check("the copy sees it and writes one", child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0);
	check("which stays when the copy ends", read_file("/tmp/fromchild") == "child");
	check("both removed", remove("/tmp/before") == 0 && remove("/tmp/fromchild") == 0);
}

// Run path with arguments and wait for it: its exit code, 255 if it didn't
std::uint32_t run_and_wait(const std::string_view path, const std::initializer_list<std::string_view> arguments)
{
	const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ALLOWED);
	if (!started) {
		return 255;
	}
	for (;;) {
		const auto status = qos::runtime::status(*started);
		if (status.status == qos::run::Status::ENDED) {
			return status.exit_code;
		}
		if (status.status != qos::run::Status::RUNNING) {
			return 255;
		}
		qos::runtime::rest(10000);
	}
}

void check_ended_program()
{
	check("a program fills its /tmp and ends", run_and_wait("data/test/tmptest", {"fill"}) == 0);	// heaps grown once
	static_cast<void>(fs::exists("tmp"));	// fs drops ended programs' mounts at its next call
	const auto before = settled_frames();
	const bool is_run = run_and_wait("data/test/tmptest", {"fill"}) == 0;
	static_cast<void>(fs::exists("tmp"));
	check("again: every frame back", is_run && is_near(settled_frames(), before));

	const auto churning = qos::runtime::run("data/test/tmptest", {"churn"}, qos::run::Sharing::ALLOWED);
	qos::runtime::rest(300000);
	bool has_ended = churning && qos::runtime::end(*churning) == qos::run::EndResult::ENDING;
	for (std::uint32_t look = 0; has_ended && look < 200; ++look) {
		if (qos::runtime::status(*churning).status == qos::run::Status::ENDED) {
			break;
		}
		qos::runtime::rest(10000);
	}
	has_ended = has_ended && qos::runtime::status(*churning).status == qos::run::Status::ENDED;
	static_cast<void>(fs::exists("tmp"));
	check("one ended while it writes: every frame back", has_ended && is_near(settled_frames(), before));
}

void check_program_in_tmp()
{
	const auto size = fs::size("bin/echo");
	bool is_copied = size != fs::NO_SIZE && fs::create("tmp/echo");
	for (std::uint32_t at = 0; is_copied && at < size; at += CHUNK) {
		const auto part = static_cast<std::uint32_t>(std::min<std::uint64_t>(CHUNK, size - at));
		is_copied = fs::read("bin/echo", at, std::span<char>{reinterpret_cast<char *>(chunk), part}) == part
			&& fs::write("tmp/echo", at, chunk_bytes(part)) == part;
	}
	check("a program copied into /tmp", is_copied && fs::set_flags("tmp/echo", fs::EXECUTABLE));
	check("runs from there", run_and_wait("tmp/echo", {"ran from /tmp"}) == 0);
	check("removed", fs::remove("tmp/echo"));
}

void run_block_checks()
{
	check_big_file();
	check_many_files();
	check_limit();
	check_copy();
	check_ended_program();
	check_program_in_tmp();
}

// "churn": files in /tmp written, cut and removed until it is ended
[[noreturn]] void churn()
{
	static_cast<void>(fs::exists("tmp") || fs::mount("tmp", fs::Layer::MEMORY));
	for (;;) {
		static_cast<void>(fs::create("tmp/c") && write_pattern("tmp/c", FILL_BYTES) == FILL_BYTES
			&& fs::truncate("tmp/c", 100) && fs::remove("tmp/c"));
	}
}

// "fill": FILL_BYTES in files in /tmp, left there
bool fill()
{
	return (fs::exists("tmp") || fs::mount("tmp", fs::Layer::MEMORY)) && fs::create("tmp/a") && write_pattern("tmp/a", FILL_BYTES / 2) == FILL_BYTES / 2
		&& fs::create("tmp/b") && write_pattern("tmp/b", FILL_BYTES / 2) == FILL_BYTES / 2;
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
	} else if (arguments.size() == 1 && arguments[0] == "churn") {
		detail::churn();
	} else if (arguments.size() == 1 && arguments[0] == "fill") {
		return detail::fill() ? 0 : 1;
	} else if (arguments.empty()) {
		detail::run_checks();
		detail::run_block_checks();
	} else {
		qos::runtime::println("usage: tmptest [plain|keep|fill|churn]");
		return 255;
	}
	qos::runtime::println("tmptest: {} failed", detail::failures);
	return detail::failures;
}
