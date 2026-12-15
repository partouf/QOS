// The Linux system calls for files (files.h), with libposix
#include "files.h"
#include "translation.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace linux_layer::files::detail {

using namespace std::literals;

std::string program;	// absolute

// Where QOS has the file a Linux program calls path. All paths go through
// here: so far every program sees QOS's own files.
const char *path_of(const char *path) { return path; }

bool is_own_program(const std::string_view path) { return path == "/proc/self/exe"sv; }

constexpr std::uint32_t BASIC_STATUS = 0x7FF;	// statx's mask: type, mode, links, owner, times, inode, size, blocks

// Linux's struct termios, as ioctl(TCGETS) fills it
struct Terminal {
	std::uint32_t input, output, control, local;
	std::uint8_t line;
	std::uint8_t characters[19];
};
constexpr std::uint32_t TCGETS = 0x5401;
constexpr std::uint32_t LINE_AT_A_TIME_WITH_ECHO = 0x1 | 0x2 | 0x8;	// ISIG, ICANON, ECHO

} // namespace linux_layer::files::detail

namespace linux_layer::files {

void set_program(const char *path)
{
	char directory[256];
	detail::program = path[0] == '/' || getcwd(directory, sizeof(directory)) == nullptr ? std::string{path}
		: std::string{directory} + (directory[std::strlen(directory) - 1] == '/' ? "" : "/") + path;
}

std::int32_t open_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, const std::uint32_t mode)
{
	const auto *opened = detail::is_own_program(path) ? detail::program.c_str() : detail::path_of(path);
	return translation::result_of(openat(translation::directory(directory), opened, translation::open_flags(flags),
		static_cast<int>(mode)));
}

std::int32_t seek_far(const std::uint32_t descriptor, const std::uint32_t offset_high, const std::uint32_t offset_low,
	std::int64_t *result, const std::uint32_t whence)
{
	const auto offset = static_cast<std::int64_t>(std::uint64_t{offset_high} << 32 | offset_low);
	const std::int64_t position = lseek(static_cast<int>(descriptor), static_cast<off_t>(offset), static_cast<int>(whence));
	if (position == -1) {
		return -translation::linux_error(errno);
	}
	*result = position;
	return 0;
}

std::int32_t read_link_at(const std::uint32_t directory, const char *path, char *into, const std::uint32_t size)
{
	if (detail::is_own_program(path)) {
		return static_cast<std::int32_t>(detail::program.copy(into, size));
	}
	return translation::result_of(readlinkat(translation::directory(directory), detail::path_of(path), into, size));
}

std::int32_t access_at(const std::uint32_t directory, const char *path, const std::uint32_t mode)
{
	return translation::result_of(faccessat(translation::directory(directory), detail::path_of(path), static_cast<int>(mode), 0));
}

std::int32_t device_control(const std::uint32_t descriptor, const std::uint32_t request, void *argument)
{
	if (request != detail::TCGETS || isatty(static_cast<int>(descriptor)) == 0) {
		return -ENOTTY;
	}
	detail::Terminal terminal{};
	terminal.local = detail::LINE_AT_A_TIME_WITH_ECHO;
	std::memcpy(argument, &terminal, sizeof(terminal));
	return 0;
}

std::int32_t status_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, Statx &into)
{
	struct stat status;
	const auto *asked = detail::is_own_program(path) ? detail::program.c_str() : detail::path_of(path);
	if (fstatat(translation::directory(directory), asked, &status, translation::at_flags(flags)) != 0) {
		return -translation::linux_error(errno);
	}
	into = Statx{};
	into.mask = detail::BASIC_STATUS;
	into.block_size = static_cast<std::uint32_t>(status.st_blksize);
	into.links = static_cast<std::uint32_t>(status.st_nlink);
	into.user = static_cast<std::uint32_t>(status.st_uid);
	into.group = static_cast<std::uint32_t>(status.st_gid);
	into.mode = static_cast<std::uint16_t>(status.st_mode);	// Linux's values
	into.inode = static_cast<std::uint64_t>(status.st_ino);
	into.size = static_cast<std::uint64_t>(status.st_size);
	into.blocks = static_cast<std::uint64_t>(status.st_blocks);
	into.accessed = {status.st_atim.tv_sec, static_cast<std::uint32_t>(status.st_atim.tv_nsec), 0};
	into.changed = {status.st_ctim.tv_sec, static_cast<std::uint32_t>(status.st_ctim.tv_nsec), 0};
	into.modified = {status.st_mtim.tv_sec, static_cast<std::uint32_t>(status.st_mtim.tv_nsec), 0};
	return 0;
}
static_assert(S_IFREG == 0100000 && S_IFDIR == 0040000 && S_IFCHR == 0020000 && S_IFLNK == 0120000, "as Linux's");
static_assert(offsetof(Statx, mode) == 28 && offsetof(Statx, size) == 40 && offsetof(Statx, accessed) == 64
	&& offsetof(Statx, modified) == 112 && offsetof(Statx, on_device_major) == 136);

} // namespace linux_layer::files
