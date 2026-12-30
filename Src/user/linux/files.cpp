// The Linux system calls for files (files.h), with libposix
#include "files.h"
#include "perf_events.h"
#include "directories.h"
#include "framebuffer.h"
#include "../compat/posix/descriptors.h"
#include "../compat/posix/shared_memory.h"
#include "files/directory_descriptors.h"
#include "files/pipe_ends.h"
#include "process.h"
#include "raw_keys.h"
#include "virtual_consoles.h"
#include "sockets.h"
#include "sound.h"
#include "translation.h"
#include "waiting.h"

#include "qos/modules/fs.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <charconv>
#include <fcntl.h>
#include <limits>
#include <poll.h>
#include <memory>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <termios.h>
#include <unistd.h>
#include <vector>
#include "detail/file_system_kinds.h"
#include "detail/terminal_settings.h"

// POSIX has it in <stdio.h>, the C library's doesn't declare it
extern "C" int renameat(int from_directory, const char *from, int to_directory, const char *to);

namespace linux_layer::files::detail {

// preadv2's and pwritev2's flags (Linux: include/uapi/linux/fs.h)
constexpr std::uint32_t RWF_HIPRI = 0x1;
constexpr std::uint32_t RWF_DSYNC = 0x2;
constexpr std::uint32_t RWF_SYNC = 0x4;
constexpr std::uint32_t RWF_NOWAIT = 0x8;


using namespace std::literals;

std::string program;	// absolute
std::string working;	// the working directory, absolute

// Where QOS has the file a Linux program calls path, with the directory
// descriptor it gave. All paths go through here: so far every program sees
// QOS's own files.
// Linux's directories of system libraries and of what programs share
// (/usr/share: terminfo, an editor's runtime files), which are in
// LINUX_ROOT: QOS's own lib/ holds QOS's (files.h)
std::string in_linux_root(std::string place)
{
	constexpr std::string_view SYSTEM[] = {"/lib", "/lib64", "/usr/lib", "/usr/lib64", "/usr/share"};
	for (const auto directory : SYSTEM) {
		if (place.starts_with(directory) && (place.size() == directory.size() || place[directory.size()] == '/')) {
			return std::string{LINUX_ROOT} + place;
		}
	}
	return place;
}

// The descriptor a path names itself, as Linux's /proc gives them:
// /dev/fd/N and /proc/self/fd/N (bash's <(...) hands those to the program
// it starts), /dev/stdin, /dev/stdout, /dev/stderr. Nothing for any other path.
std::optional<int> descriptor_named(const char *path)
{
	const std::string_view name{path};
	if (name == "/dev/stdin"sv) {
		return 0;
	}
	if (name == "/dev/stdout"sv) {
		return 1;
	}
	if (name == "/dev/stderr"sv) {
		return 2;
	}
	for (const auto prefix : {"/dev/fd/"sv, "/proc/self/fd/"sv}) {
		if (!name.starts_with(prefix)) {
			continue;
		}
		const auto digits = name.substr(prefix.size());
		int number = 0;
		const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
		if (error == std::errc{} && end == digits.data() + digits.size() && !digits.empty() && number >= 0) {
			return number;
		}
	}
	return std::nullopt;
}

std::string place_of(const std::uint32_t directory, const char *path)
{
	if (path == "/proc/self/exe"sv) {
		return program;
	}
	const int descriptor = translation::directory(directory);
	if (path[0] != '\0' && path[0] != '/' && descriptor == AT_FDCWD) {
		return in_linux_root(working + (working == "/" ? "" : "/") + path);
	}
	return in_linux_root(directories::resolve(descriptor, path));
}

// QOS's files have no inode numbers, but programs tell files apart by them
// (tar, cp: is this the same file?). So one from the absolute path (FNV-1a,
// never 0), and for an open file the one it was opened with.
std::uint64_t inode_of(const char *path)
{
	const std::unique_ptr<char, decltype(&std::free)> absolute{realpath(path, nullptr), &std::free};
	std::uint64_t hash = 0xCBF29CE484222325;
	for (const char c : std::string_view{absolute != nullptr ? absolute.get() : path}) {
		hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001B3;
	}
	return (hash & 0x7FFFFFFF) + 1;	// also for programs with 32-bit numbers
}

struct Opened {
	int descriptor;
	std::uint64_t inode;
	std::string path;	// empty: unknown
	bool follows_end;	// prepare_for_copy found it at its end
	// /dev/tty opened with O_NONBLOCK: a copy of the standard input, which
	// shares its open file (and with it whether it waits), so it is kept here
	bool is_nonblocking_terminal = false;
};
std::vector<Opened> opened;
std::vector<int> closed_by_exec;	// libposix doesn't keep the mark: a QOS program starts no other in its place

void mark(const int descriptor, const bool closes_on_exec)
{
	std::erase(closed_by_exec, descriptor);
	if (closes_on_exec) {
		closed_by_exec.push_back(descriptor);
	}
}

// What has no path (a pipe, a socket, an eventfd): one for its open file,
// which every copy of the descriptor shares and no other open file has
// (above the paths' numbers: those stay below 2^31)
std::uint64_t inode_of(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	if (found != opened.end()) {
		return found->inode;
	}
	const auto file = qos::posix::descriptors::open_file_of(descriptor);
	constexpr std::uint64_t WITHOUT_PATH = std::uint64_t{1} << 31;
	return file != qos::posix::descriptors::OpenFile::NONE ? WITHOUT_PATH + qos::posix::descriptors::index_of(file)
		: static_cast<std::uint64_t>(descriptor) + 1;
}

// To the end, if the file is one that stays there (prepare_for_copy)
void follow_end(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	if (found != opened.end() && found->follows_end) {
		lseek(descriptor, 0, SEEK_END);
	}
}

// As much as Linux reads or writes in one call; of more, the first part
std::uint32_t at_once(const std::uintptr_t asked)
{
	constexpr std::uintptr_t MOST = 0x7FFFF000;
	return static_cast<std::uint32_t>(std::min(asked, MOST));
}

// It was moved on purpose: it no longer follows the end
void stop_following(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	if (found != opened.end()) {
		found->follows_end = false;
	}
}

// What was written; with nobody to read it, the program gets SIGPIPE first
// (libposix's own is ignored: linux.cpp)
std::int32_t unless_broken(const ssize_t written)
{
	constexpr std::uint32_t BROKEN_PIPE = 13;
	const auto result = translation::result_of(written);
	if (result == -translation::linux_error(EPIPE) && process::deliver(BROKEN_PIPE) == process::Delivered::BY_DEFAULT) {
		qos::runtime::exit(128 + BROKEN_PIPE);
	}
	return result;
}

// descriptor leads nowhere any more
void forget(const int descriptor)
{
	directories::forget(descriptor);
	std::erase_if(opened, [descriptor](const Opened &file) { return file.descriptor == descriptor; });
	mark(descriptor, false);
}

bool is_nonblocking_terminal(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	return found != opened.end() && found->is_nonblocking_terminal;
}

// What is kept of descriptor, for its new copy too (-1: there is none);
// the copy, or minus the error
std::int32_t copied(const int descriptor, const int copy, const bool closes_on_exec = false)
{
	if (copy != -1) {
		const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
		opened.push_back({copy, inode_of(descriptor), found != opened.end() ? std::string{found->path} : std::string{},
			found != opened.end() && found->follows_end, found != opened.end() && found->is_nonblocking_terminal});
		mark(copy, closes_on_exec);
		directories::copy(descriptor, copy);
	}
	return translation::result_of(copy);
}

constexpr std::uint32_t WORKING_DIRECTORY = 0xFFFFFF9C;	// Linux's AT_FDCWD
constexpr std::uint32_t BASIC_STATUS = 0x7FF;	// statx's mask: type, mode, links, owner, times, inode, size, blocks

} // namespace linux_layer::files::detail

namespace linux_layer::files {

void take_working_directory()
{
	const std::unique_ptr<char, decltype(&std::free)> directory{getcwd(nullptr, 0), &std::free};
	detail::working = directory != nullptr ? directory.get() : "/";
}

const std::string &working_directory() { return detail::working; }

std::string place_of(const char *path) { return detail::place_of(detail::WORKING_DIRECTORY, path); }

#if defined(__x86_64__)

std::int32_t file_system_of(const char *path, FileSystemStatus &into)
{
	return detail::describe_file_system(detail::place_of(detail::WORKING_DIRECTORY, path), into);
}

std::int32_t file_system_of(const std::uint32_t descriptor, FileSystemStatus &into)
{
	if (is_memory(static_cast<int>(descriptor)) || sockets::is_socket(descriptor)) {
		const bool is_memory_file = is_memory(static_cast<int>(descriptor));
		into = FileSystemStatus{};
		into.type = is_memory_file ? detail::TMPFS_MAGIC : detail::SOCKFS_MAGIC;
		into.block_size = qos::runtime::PAGE_SIZE;
		into.fragment_size = qos::runtime::PAGE_SIZE;
		into.name_length = detail::LONG_NAME_LENGTH;
		return 0;
	}
	const auto place = path_behind(static_cast<int>(descriptor));	// unknown: the root's
	return detail::describe_file_system(place.empty() ? std::string{"/"} : place, into);
}
#endif

void set_program(const std::string &path) { detail::program = path; }

void close_for_exec()
{
	const auto marked = detail::closed_by_exec;	// a copy: closing changes it
	for (const int descriptor : marked) {
		close_one(static_cast<std::uint32_t>(descriptor));
	}
}

bool is_memory(const int descriptor)
{
	return qos::posix::descriptors::operations_of(descriptor) == &qos::posix::shared_memory::OPERATIONS;
}

std::optional<framebuffer::Screen> framebuffer_of(const int descriptor)
{
	return framebuffer::screen_of(path_behind(descriptor));
}

std::string path_behind(const int descriptor)
{
	const auto found = std::ranges::find(detail::opened, descriptor, &detail::Opened::descriptor);
	return found != detail::opened.end() ? found->path : std::string{};
}

qos::posix::pipe_ends::Placed stream_for_program(const int descriptor, std::vector<qos::posix::descriptors::OpenFile> &handed)
{
	const auto file = qos::posix::descriptors::open_file_of(descriptor);
	auto placed = qos::posix::pipe_ends::place(descriptor, file, handed);
	return placed ? std::move(*placed) : qos::posix::pipe_ends::Placed{0, path_behind(descriptor)};
}

std::int32_t open_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, const std::uint32_t mode)
{
	const int own_flags = translation::open_flags(flags);
	if (const auto named = detail::descriptor_named(path)) {	// open again: a copy, as for a pipe on Linux
		if (fcntl(*named, F_GETFD) == -1) {
			return -ENOENT;
		}
		return detail::copied(*named, dup(*named), (own_flags & O_CLOEXEC) != 0);
	}
	const auto place = detail::place_of(directory, path);
	if (place == "/dev/tty") {	// the program's terminal: its input again
		const int descriptor = isatty(STDIN_FILENO) != 0 ? dup(STDIN_FILENO) : -1;
		if (descriptor == -1) {
			return -translation::linux_error(ENXIO);
		}
		detail::opened.push_back({descriptor, detail::inode_of(place.c_str()), place, false, (own_flags & O_NONBLOCK) != 0});
		return descriptor;
	}
	if (place == sound::PATH) {	// only its number is the C library's
		if (const auto error = sound::start(); error != 0) {
			return error;
		}
		const int descriptor = open("/dev/null", O_RDWR);
		if (descriptor == -1) {
			return -translation::linux_error(errno);
		}
		detail::opened.push_back({descriptor, detail::inode_of(place.c_str()), place, false});
		return descriptor;
	}
	if ((own_flags & O_DIRECTORY) == 0) {
		int descriptor = openat(translation::directory(directory), place.c_str(), own_flags, static_cast<int>(mode));
		if (qos::posix::directory_descriptors::path_of(descriptor)) {	// libposix's: listed here instead (directories.h)
			close(descriptor);
			descriptor = -1;
			errno = EISDIR;
		}
		if (descriptor != -1) {
			detail::opened.push_back({descriptor, detail::inode_of(place.c_str()), place, false});
			detail::mark(descriptor, (own_flags & O_CLOEXEC) != 0);
		}
		if (descriptor != -1 || errno != EISDIR) {
			return translation::result_of(descriptor);
		}
	}
	const auto descriptor = directories::open(place.c_str(), own_flags, translation::is_only_path(flags));
	if (descriptor >= 0) {
		detail::mark(descriptor, (own_flags & O_CLOEXEC) != 0);
	}
	return descriptor;
}

std::int32_t read_from(const std::uint32_t descriptor, void *into, const std::uintptr_t asked)
{
	const auto size = detail::at_once(asked);
	if (raw_keys::is_on() && isatty(static_cast<int>(descriptor)) != 0) {
		return raw_keys::read(into, size);
	}
	if (detail::is_nonblocking_terminal(static_cast<int>(descriptor)) && size != 0) {
		pollfd typed{.fd = static_cast<int>(descriptor), .events = POLLIN, .revents = 0};
		if (poll(&typed, 1, 0) == 0) {
			return -EAGAIN;	// as Linux's: nothing typed, and it doesn't wait
		}
	}
	if (directories::is_open(static_cast<int>(descriptor))) {
		return -EISDIR;
	}
	const int own = static_cast<int>(descriptor);
	return translation::result_of(waiting::unlocked_while_waiting(own, POLLIN, 0, false, [own, into, size] {
		return read(own, into, size);
	}));
}

void prepare_for_copy()
{
	for (auto &file : detail::opened) {
		struct stat status;
		const bool can_write = (fcntl(file.descriptor, F_GETFL) & O_ACCMODE) != O_RDONLY;
		// once it follows, a copy may have written on: this position is
		// behind then, and it still follows
		file.follows_end = file.follows_end || (can_write && fstat(file.descriptor, &status) == 0 && S_ISREG(status.st_mode)
			&& lseek(file.descriptor, 0, SEEK_CUR) >= status.st_size);
	}
}

std::int32_t write_to(const std::uint32_t descriptor, const void *from, const std::uintptr_t asked)
{
	const auto size = detail::at_once(asked);
	if (path_behind(static_cast<int>(descriptor)) == sound::PATH) {
		return sound::write(from, size);
	}
	detail::follow_end(static_cast<int>(descriptor));
	const int own = static_cast<int>(descriptor);
	auto written = waiting::unlocked_while_waiting(own, POLLOUT, 0, false, [own, from, size] {
		return write(own, from, size);
	});
	if (const auto screen = framebuffer_of(static_cast<int>(descriptor))) {
		// the module display takes a part at a time; on Linux it is one write
		while (written > 0 && static_cast<std::uint32_t>(written) < size) {
			const auto more = write(static_cast<int>(descriptor), static_cast<const char *>(from) + written, size - written);
			if (more <= 0) {
				break;
			}
			written += more;
		}
		framebuffer::written(*screen);
	}
	return detail::unless_broken(written);
}

std::int32_t read_at(const std::uint32_t descriptor, void *into, const std::uintptr_t size, const std::int64_t offset)
{
	if (offset < 0) {
		return -EINVAL;
	}
	return translation::result_of(pread(static_cast<int>(descriptor), into, size, static_cast<off_t>(offset)));
}

std::int32_t write_at(const std::uint32_t descriptor, const void *from, const std::uintptr_t size, const std::int64_t offset)
{
	if (offset < 0) {
		return -EINVAL;
	}
	return detail::unless_broken(pwrite(static_cast<int>(descriptor), from, size, static_cast<off_t>(offset)));
}

std::int32_t write_parts(const std::uint32_t descriptor, const void *parts, const std::uint32_t count)
{
	detail::follow_end(static_cast<int>(descriptor));
	return detail::unless_broken(writev(static_cast<int>(descriptor), static_cast<const iovec *>(parts), static_cast<int>(count)));
}

std::int32_t read_parts_at(const std::uint32_t descriptor, const void *parts, const std::uint32_t count, const std::int64_t offset,
	const std::uint32_t flags, const bool flags_allowed)
{
	if ((flags & ~(detail::RWF_HIPRI | detail::RWF_NOWAIT)) != 0) {
		return -EOPNOTSUPP;
	}
	const auto *const vector = static_cast<const iovec *>(parts);
	if (offset == -1 && flags_allowed) {
		return sockets::is_socket(descriptor) ? sockets::read_parts(descriptor, parts, count)
			: translation::result_of(readv(static_cast<int>(descriptor), vector, static_cast<int>(count)));
	}
	if (offset < 0) {
		return -EINVAL;
	}
	if (sockets::is_socket(descriptor)) {
		return -ESPIPE;
	}
	return translation::result_of(preadv(static_cast<int>(descriptor), vector, static_cast<int>(count), static_cast<off_t>(offset)));
}

std::int32_t write_parts_at(const std::uint32_t descriptor, const void *parts, const std::uint32_t count, const std::int64_t offset,
	const std::uint32_t flags, const bool flags_allowed)
{
	if ((flags & ~(detail::RWF_HIPRI | detail::RWF_NOWAIT | detail::RWF_DSYNC | detail::RWF_SYNC)) != 0) {
		return -EOPNOTSUPP;
	}
	std::int32_t written;
	if (offset == -1 && flags_allowed) {
		written = sockets::is_socket(descriptor) ? sockets::write_parts(descriptor, parts, count)
			: write_parts(descriptor, parts, count);
	} else if (offset < 0) {
		return -EINVAL;
	} else if (sockets::is_socket(descriptor)) {
		return -ESPIPE;
	} else {
		written = detail::unless_broken(pwritev(static_cast<int>(descriptor), static_cast<const iovec *>(parts),
			static_cast<int>(count), static_cast<off_t>(offset)));
	}
	if (written >= 0 && (flags & (detail::RWF_DSYNC | detail::RWF_SYNC)) != 0 && !sockets::is_socket(descriptor)
		&& fsync(static_cast<int>(descriptor)) != 0) {
		return -translation::linux_error(errno);
	}
	return written;
}

std::int32_t close_one(const std::uint32_t descriptor)
{
	detail::forget(static_cast<int>(descriptor));
	return translation::result_of(close(static_cast<int>(descriptor)));
}

std::int32_t close_range(const std::uint32_t first, const std::uint32_t last, const std::uint32_t flags)
{
	constexpr std::uint32_t UNSHARE = 2;		// CLOSE_RANGE_UNSHARE
	constexpr std::uint32_t CLOSE_ON_EXEC = 4;	// CLOSE_RANGE_CLOEXEC
	if ((flags & ~(UNSHARE | CLOSE_ON_EXEC)) != 0 || first > last) {
		return -EINVAL;
	}
	const auto count = static_cast<std::uint32_t>(qos::posix::descriptors::limit());
	for (auto descriptor = first; descriptor <= last && descriptor < count; ++descriptor) {
		if (qos::posix::descriptors::operations_of(static_cast<int>(descriptor)) == nullptr) {
			continue;
		}
		if ((flags & CLOSE_ON_EXEC) != 0) {
			static_cast<void>(control(descriptor, F_SETFD, FD_CLOEXEC));
		} else {
			static_cast<void>(close_one(descriptor));
		}
	}
	return 0;
}

std::int32_t duplicate(const std::uint32_t descriptor)
{
	return detail::copied(static_cast<int>(descriptor), dup(static_cast<int>(descriptor)));
}

std::int32_t duplicate_to(const std::uint32_t descriptor, const std::uint32_t target, const bool closes_on_exec)
{
	const int copy = dup2(static_cast<int>(descriptor), static_cast<int>(target));
	if (copy != -1 && descriptor != target) {
		detail::forget(copy);	// what it led to before
	}
	return descriptor == target ? translation::result_of(copy) : detail::copied(static_cast<int>(descriptor), copy, closes_on_exec);
}

std::int64_t seek(const std::uint32_t descriptor, const std::int64_t offset, const std::uint32_t whence)
{
	if (directories::is_open(static_cast<int>(descriptor))) {
		return whence == SEEK_SET ? directories::seek(static_cast<int>(descriptor), offset) : -EINVAL;
	}
	if (offset != 0 || whence != SEEK_CUR) {
		detail::stop_following(static_cast<int>(descriptor));
	}
	const std::int64_t position = lseek(static_cast<int>(descriptor), static_cast<off_t>(offset), static_cast<int>(whence));
	return position == -1 ? -translation::linux_error(errno) : position;
}

std::int32_t seek_far(const std::uint32_t descriptor, const std::uint32_t offset_high, const std::uint32_t offset_low,
	std::int64_t *result, const std::uint32_t whence)
{
	const auto offset = static_cast<std::int64_t>(std::uint64_t{offset_high} << 32 | offset_low);
	if (directories::is_open(static_cast<int>(descriptor))) {
		const auto moved = whence == SEEK_SET ? directories::seek(static_cast<int>(descriptor), offset) : -EINVAL;
		*result = moved < 0 ? *result : moved;
		return moved < 0 ? moved : 0;
	}
	if (offset != 0 || whence != SEEK_CUR) {
		detail::stop_following(static_cast<int>(descriptor));
	}
	const std::int64_t position = lseek(static_cast<int>(descriptor), static_cast<off_t>(offset), static_cast<int>(whence));
	if (position == -1) {
		return -translation::linux_error(errno);
	}
	*result = position;
	return 0;
}

std::int32_t read_link_at(const std::uint32_t directory, const char *path, char *into, const std::uint32_t size)
{
	if (const auto named = detail::descriptor_named(path); named && std::string_view{path}.starts_with("/proc/self/fd/")) {
		if (fcntl(*named, F_GETFD) == -1) {
			return -ENOENT;
		}
		const auto behind = path_behind(*named);	// Linux's names: the path, or pipe:[N] for what has none
		const auto target = !behind.empty() ? behind : "pipe:[" + std::to_string(*named) + "]";
		return static_cast<std::int32_t>(target.copy(into, size));
	}
	const auto place = detail::place_of(directory, path);
	if (place == detail::program && path != detail::program) {	// /proc/self/exe
		return static_cast<std::int32_t>(place.copy(into, size));
	}
	return translation::result_of(readlinkat(translation::directory(directory), place.c_str(), into, size));
}

std::int32_t access_at(const std::uint32_t directory, const char *path, const std::uint32_t mode)
{
	if (const auto named = detail::descriptor_named(path)) {
		return fcntl(*named, F_GETFD) == -1 ? -ENOENT : 0;
	}
	return translation::result_of(faccessat(translation::directory(directory), detail::place_of(directory, path).c_str(),
		static_cast<int>(mode), 0));
}

std::int32_t make_directory_at(const std::uint32_t directory, const char *path, const std::uint32_t mode)
{
	return translation::result_of(mkdirat(translation::directory(directory), detail::place_of(directory, path).c_str(), mode));
}

std::int32_t rename_at(const std::uint32_t from_directory, const char *from, const std::uint32_t to_directory, const char *to)
{
	return translation::result_of(renameat(translation::directory(from_directory), detail::place_of(from_directory, from).c_str(),
		translation::directory(to_directory), detail::place_of(to_directory, to).c_str()));
}

std::int32_t link_at(const std::uint32_t from_directory, const char *from, const std::uint32_t to_directory, const char *to,
	const std::uint32_t flags)
{
	return translation::result_of(linkat(translation::directory(from_directory), detail::place_of(from_directory, from).c_str(),
		translation::directory(to_directory), detail::place_of(to_directory, to).c_str(), static_cast<int>(flags)));
}

std::int32_t make_link_at(const char *target, const std::uint32_t directory, const char *path)
{
	return translation::result_of(symlinkat(target, translation::directory(directory), detail::place_of(directory, path).c_str()));
}

std::int32_t remove_at(const std::uint32_t directory, const char *path, const std::uint32_t flags)
{
	constexpr std::uint32_t LINUX_AT_REMOVEDIR = 0x200;
	return translation::result_of(unlinkat(translation::directory(directory), detail::place_of(directory, path).c_str(),
		(flags & LINUX_AT_REMOVEDIR) != 0 ? AT_REMOVEDIR : 0));
}

std::int32_t change_mode_at(const std::uint32_t directory, const char *path, const std::uint32_t mode)
{
	return translation::result_of(fchmodat(translation::directory(directory), detail::place_of(directory, path).c_str(), mode, 0));
}

std::int32_t change_owner_at(const std::uint32_t directory, const char *path, const std::uint32_t user, const std::uint32_t group,
	const std::uint32_t flags)
{
	const int descriptor = translation::directory(directory);
	const auto place = path == nullptr || path[0] == '\0' ? std::string{} : detail::place_of(directory, path);
	const int options = translation::at_flags(flags);
	struct stat status;
	const bool is_open_one = path == nullptr || (path[0] == '\0' && (options & AT_EMPTY_PATH) != 0);
	if ((is_open_one ? fstat(descriptor, &status) : fstatat(descriptor, place.c_str(), &status, options)) != 0) {
		return -translation::linux_error(errno);
	}
	const int done = is_open_one ? fchown(descriptor, user, group) : fchownat(descriptor, place.c_str(), user, group, options);
	return translation::result_of(done);
}

std::int32_t touch_at(const std::uint32_t directory, const char *path)
{
	struct stat status;
	return path == nullptr ? translation::result_of(fstat(static_cast<int>(directory), &status))
		: access_at(directory, path, F_OK);
}

std::int32_t truncate(const char *path, const std::uint64_t size)
{
	return translation::result_of(::truncate(detail::place_of(detail::WORKING_DIRECTORY, path).c_str(), static_cast<off_t>(size)));
}

std::int32_t truncate(const std::uint32_t descriptor, const std::uint64_t size)
{
	return translation::result_of(ftruncate(static_cast<int>(descriptor), static_cast<off_t>(size)));
}

std::int32_t allocate(const std::uint32_t descriptor, const std::uint32_t mode, const std::int64_t offset, const std::int64_t length)
{
	if (mode != 0) {
		return -EOPNOTSUPP;
	}
	if (offset < 0 || length <= 0 || length > std::numeric_limits<std::int64_t>::max() - offset) {
		return -EINVAL;
	}
	struct stat status;
	if (fstat(static_cast<int>(descriptor), &status) != 0) {
		return translation::result_of(-1);
	}
	const auto end = offset + length;
	return end <= status.st_size ? 0 : truncate(descriptor, static_cast<std::uint64_t>(end));
}

std::int32_t control(const std::uint32_t descriptor, const std::uint32_t command, const std::uint32_t argument)
{
	const int own = static_cast<int>(descriptor);
	switch (command) {	// Linux's numbers
	case 0: return detail::copied(own, fcntl(own, F_DUPFD, argument));
	case 1:
		return fcntl(own, F_GETFD) == -1 ? translation::result_of(-1)
			: std::ranges::contains(detail::closed_by_exec, own) ? FD_CLOEXEC : 0;
	case 2:
		if (fcntl(own, F_SETFD, argument) == -1) {
			return translation::result_of(-1);
		}
		detail::mark(own, (argument & FD_CLOEXEC) != 0);
		return 0;
	case 3: {
		const int flags = fcntl(own, F_GETFL);
		const int seen = detail::is_nonblocking_terminal(own) ? flags | O_NONBLOCK : flags;
		return flags == -1 ? translation::result_of(-1) : static_cast<std::int32_t>(translation::linux_open_flags(seen));
	}
	case 4:
		if (const auto tty = std::ranges::find(detail::opened, own, &detail::Opened::descriptor);
			tty != detail::opened.end() && tty->path == "/dev/tty") {
			tty->is_nonblocking_terminal = (translation::open_flags(argument) & O_NONBLOCK) != 0;
			return 0;	// its own: the standard input's open file stays as it is
		}
		if (isatty(own) != 0) {
			raw_keys::set_waiting((translation::open_flags(argument) & O_NONBLOCK) == 0);
		}
		return translation::result_of(fcntl(own, F_SETFL, translation::open_flags(argument)));
	case 1030: return detail::copied(own, fcntl(own, F_DUPFD_CLOEXEC, argument), true);
	default: return -EINVAL;
	}
}

std::int32_t make_pipe(std::int32_t *ends, const std::uint32_t flags)
{
	int own[2];
	if (pipe2(own, translation::open_flags(flags)) != 0) {
		return -translation::linux_error(errno);
	}
	for (int i = 0; i < 2; ++i) {
		ends[i] = own[i];
		detail::mark(own[i], (translation::open_flags(flags) & O_CLOEXEC) != 0);
	}
	return 0;
}

std::int32_t make_memory(const char *name, const std::uint32_t flags)
{
	constexpr std::uint32_t CLOSE_ON_EXEC = 1;	// MFD_CLOEXEC; MFD_ALLOW_SEALING (2) accepted, nothing more
	if ((flags & ~std::uint32_t{3}) != 0) {
		return -EINVAL;
	}
	const int own = memfd_create(name, flags & CLOSE_ON_EXEC);
	if (own < 0) {
		return -translation::linux_error(errno);
	}
	detail::mark(own, (flags & CLOSE_ON_EXEC) != 0);
	return own;
}

std::int32_t working_directory(char *into, const std::uint32_t size)
{
	if (detail::working.size() >= size) {
		return -ERANGE;
	}
	detail::working.copy(into, detail::working.size());
	into[detail::working.size()] = '\0';
	return static_cast<std::int32_t>(detail::working.size() + 1);	// Linux counts the '\0'
}

std::int32_t change_directory(const char *path)
{
	const auto place = detail::place_of(detail::WORKING_DIRECTORY, path);
	struct stat status;
	if (stat(place.c_str(), &status) != 0) {
		return -translation::linux_error(errno);
	}
	if (!S_ISDIR(status.st_mode)) {
		return -ENOTDIR;
	}
	if (access(place.c_str(), X_OK) != 0) {
		return -translation::linux_error(errno);
	}
	const std::unique_ptr<char, decltype(&std::free)> absolute{realpath(place.c_str(), nullptr), &std::free};
	if (absolute == nullptr) {
		return -translation::linux_error(errno);
	}
	detail::working = absolute.get();
	return 0;
}

std::int32_t change_directory(const std::uint32_t descriptor)
{
	const int own = static_cast<int>(descriptor);
	return directories::is_open(own) ? change_directory(directories::path_of(own).c_str())
		: -(fcntl(own, F_GETFD) == -1 ? EBADF : ENOTDIR);
}

std::int32_t device_control(const std::uint32_t descriptor, const std::uint32_t request, void *argument)
{
	if (const auto screen = framebuffer_of(static_cast<int>(descriptor))) {
		return framebuffer::control(*screen, request, argument);
	}
	if (path_behind(static_cast<int>(descriptor)) == sound::PATH) {
		return sound::control(request, argument);
	}
	if (perf_events::is_event(descriptor)) {
		return perf_events::control(descriptor, request, argument);
	}
	// for every kind of descriptor (libuv: its stdio a pipe or socket)
	constexpr std::uint32_t FIONBIO = 0x5421;	// *argument (int): O_NONBLOCK on or off
	constexpr std::uint32_t FIONCLEX = 0x5450;	// close-on-exec off
	constexpr std::uint32_t FIOCLEX = 0x5451;	// and on
	constexpr std::uint32_t LINUX_NONBLOCK = 0x800;	// O_NONBLOCK's value on Linux
	switch (request) {
	case FIONBIO: {
		const auto flags = control(descriptor, 3, 0);	// F_GETFL, F_SETFL with Linux's flags
		if (flags < 0) {
			return flags;
		}
		const bool is_on = *static_cast<const int *>(argument) != 0;
		return control(descriptor, 4, is_on ? (static_cast<std::uint32_t>(flags) | LINUX_NONBLOCK)
			: (static_cast<std::uint32_t>(flags) & ~LINUX_NONBLOCK));
	}
	case FIOCLEX: return control(descriptor, 2, FD_CLOEXEC);
	case FIONCLEX: return control(descriptor, 2, 0);
	default: break;
	}
	if (isatty(static_cast<int>(descriptor)) == 0) {
		return -ENOTTY;
	}
	if (request >= detail::TCSETS && request <= detail::TCSETSF) {
		return detail::set_terminal(static_cast<int>(descriptor), *static_cast<const detail::Terminal *>(argument));
	}
	if (virtual_consoles::is_request(request)) {
		return virtual_consoles::control(request, argument);
	}
	if (request != detail::TCGETS && request != detail::TIOCGWINSZ_OF_LINUX) {
		return raw_keys::control(request, argument);
	}
	if (request == detail::TIOCGWINSZ_OF_LINUX) {	// struct winsize is the same
		return translation::result_of(ioctl(static_cast<int>(descriptor), TIOCGWINSZ, argument));
	}
	const auto terminal = detail::terminal_of(static_cast<int>(descriptor));
	std::memcpy(argument, &terminal, sizeof(terminal));
	return 0;
}

std::int32_t status_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, Statx &into)
{
	struct stat status;
	const int descriptor = translation::directory(directory);
	// the directory itself, by its descriptor, what path names, or the
	// descriptor it names (/dev/fd/N: fstat)
	const auto named = detail::descriptor_named(path);
	const auto place = named ? std::string{} : path[0] == '\0' && directories::is_open(descriptor) ? directories::path_of(descriptor)
		: detail::place_of(directory, path);
	const int got = named ? fstat(*named, &status) : fstatat(descriptor, place.c_str(), &status, translation::at_flags(flags));
	if (got != 0) {
		return -translation::linux_error(errno);
	}
	into = Statx{};
	into.mask = detail::BASIC_STATUS;
	into.block_size = static_cast<std::uint32_t>(status.st_blksize);
	into.links = static_cast<std::uint32_t>(status.st_nlink);
	into.user = static_cast<std::uint32_t>(status.st_uid);
	into.group = static_cast<std::uint32_t>(status.st_gid);
	into.mode = static_cast<std::uint16_t>(status.st_mode);
	into.inode = named ? detail::inode_of(*named) : place.empty() ? detail::inode_of(descriptor) : detail::inode_of(place.c_str());
	into.size = static_cast<std::uint64_t>(status.st_size);
	constexpr std::uint32_t STATUS_BLOCK = 512;	// statx's unit, whatever the file system's; libposix leaves st_blocks 0
	into.blocks = S_ISREG(status.st_mode) ? (into.size + STATUS_BLOCK - 1) / STATUS_BLOCK : 0;
	into.accessed = {status.st_atim.tv_sec, static_cast<std::uint32_t>(status.st_atim.tv_nsec), 0};
	into.changed = {status.st_ctim.tv_sec, static_cast<std::uint32_t>(status.st_ctim.tv_nsec), 0};
	into.modified = {status.st_mtim.tv_sec, static_cast<std::uint32_t>(status.st_mtim.tv_nsec), 0};
	return 0;
}
#if defined(__x86_64__)
std::int32_t status_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, Stat &into)
{
	Statx status;
	if (const auto result = status_at(directory, path, flags, status); result != 0) {
		return result;
	}
	into = Stat{};
	into.inode = status.inode;
	into.links = status.links;
	into.mode = status.mode;
	into.user = status.user;
	into.group = status.group;
	into.size = static_cast<std::int64_t>(status.size);
	into.block_size = status.block_size;
	into.blocks = static_cast<std::int64_t>(status.blocks);
	into.accessed = {status.accessed.seconds, status.accessed.nanoseconds};
	into.modified = {status.modified.seconds, status.modified.nanoseconds};
	into.changed = {status.changed.seconds, status.changed.nanoseconds};
	return 0;
}
static_assert(offsetof(Stat, mode) == 24 && offsetof(Stat, size) == 48 && offsetof(Stat, accessed) == 72);
#endif

static_assert(S_IFREG == 0100000 && S_IFDIR == 0040000 && S_IFCHR == 0020000 && S_IFLNK == 0120000, "as Linux's");
static_assert(offsetof(Statx, mode) == 28 && offsetof(Statx, size) == 40 && offsetof(Statx, accessed) == 64
	&& offsetof(Statx, modified) == 112 && offsetof(Statx, on_device_major) == 136);

} // namespace linux_layer::files
