// The Linux system calls for files (files.h), with libposix
#include "files.h"
#include "directories.h"
#include "framebuffer.h"
#include "../compat/posix/shared_memory.h"
#include "process.h"
#include "raw_keys.h"
#include "sockets.h"
#include "sound.h"
#include "translation.h"

#include "qos/modules/display.h"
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
#include <fcntl.h>
#include <limits>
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

// POSIX has it in <stdio.h>, the C library's doesn't declare it
extern "C" int renameat(int from_directory, const char *from, int to_directory, const char *to);

namespace linux_layer::files::detail {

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

std::uint64_t inode_of(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	return found != opened.end() ? found->inode : static_cast<std::uint64_t>(descriptor) + 1;
}

// To the end, if the file is one that stays there (prepare_for_copy)
void follow_end(const int descriptor)
{
	const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
	if (found != opened.end() && found->follows_end) {
		lseek(descriptor, 0, SEEK_END);
	}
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

// What is kept of descriptor, for its new copy too (-1: there is none);
// the copy, or minus the error
std::int32_t copied(const int descriptor, const int copy, const bool closes_on_exec = false)
{
	if (copy != -1) {
		const auto found = std::ranges::find(opened, descriptor, &Opened::descriptor);
		opened.push_back({copy, inode_of(descriptor), found != opened.end() ? std::string{found->path} : std::string{},
			found != opened.end() && found->follows_end});
		mark(copy, closes_on_exec);
		directories::copy(descriptor, copy);
	}
	return translation::result_of(copy);
}

constexpr std::uint32_t WORKING_DIRECTORY = 0xFFFFFF9C;	// Linux's AT_FDCWD
constexpr std::uint32_t BASIC_STATUS = 0x7FF;	// statx's mask: type, mode, links, owner, times, inode, size, blocks

// Linux's struct termios, as ioctl(TCGETS) fills it
struct Terminal {
	std::uint32_t input, output, control, local;
	std::uint8_t line;
	std::uint8_t characters[19];
};
constexpr std::uint32_t TCGETS = 0x5401;
constexpr std::uint32_t TCSETS = 0x5402;	// and TCSETSW
constexpr std::uint32_t TCSETSF = 0x5404;
constexpr std::uint32_t TIOCGWINSZ_OF_LINUX = 0x5413;
// Its bits that QOS's terminals have too
constexpr std::uint32_t SIGNALS = 0x1;		// local: ISIG
constexpr std::uint32_t LINE_AT_A_TIME = 0x2;	// ICANON
constexpr std::uint32_t WITH_ECHO = 0x8;	// ECHO
constexpr std::uint32_t RETURN_IS_NEWLINE = 0x100;	// input: ICRNL
constexpr std::uint32_t PROCESSED_OUTPUT = 0x1;	// output: OPOST
constexpr std::uint32_t NEWLINE_RETURNS = 0x4;	// output: ONLCR
constexpr std::uint32_t MOST_TIME = 5;		// characters: VTIME, VMIN
constexpr std::uint32_t LEAST_COUNT = 6;
// The control characters' places in Linux's c_cc (QOS's C library has others)
constexpr std::uint32_t INTERRUPT = 0, QUIT = 1, ERASE = 2, KILL_LINE = 3, END_OF_FILE = 4, START = 8, STOP = 9,
	SUSPEND = 10, REPRINT = 12, WORD_ERASE = 14, LITERAL_NEXT = 15;

// Linux's c_cc from QOS's (the erase character above all: Backspace's DEL,
// which vim takes from here); those QOS's C library hasn't, as Linux starts
void put_characters(Terminal &terminal, const termios &own)
{
	terminal.characters[INTERRUPT] = own.c_cc[VINTR];
	terminal.characters[QUIT] = own.c_cc[VQUIT];
	terminal.characters[ERASE] = own.c_cc[VERASE];
	terminal.characters[KILL_LINE] = own.c_cc[VKILL];
	terminal.characters[END_OF_FILE] = own.c_cc[VEOF];
	terminal.characters[START] = own.c_cc[VSTART];
	terminal.characters[STOP] = own.c_cc[VSTOP];
	terminal.characters[SUSPEND] = own.c_cc[VSUSP];
	terminal.characters[REPRINT] = 0x12;	// ^R
	terminal.characters[WORD_ERASE] = 0x17;	// ^W
	terminal.characters[LITERAL_NEXT] = 0x16;	// ^V
}

Terminal terminal_of(const int descriptor)
{
	Terminal terminal{};
	termios own{};
	if (tcgetattr(descriptor, &own) != 0) {
		terminal.local = SIGNALS | LINE_AT_A_TIME | WITH_ECHO;	// an output: as a terminal starts
		terminal.output = PROCESSED_OUTPUT | NEWLINE_RETURNS;
		return terminal;
	}
	terminal.input = (own.c_iflag & ICRNL) != 0 ? RETURN_IS_NEWLINE : 0;
	terminal.output = ((own.c_oflag & OPOST) != 0 ? PROCESSED_OUTPUT : 0) | ((own.c_oflag & ONLCR) != 0 ? NEWLINE_RETURNS : 0);
	terminal.local = SIGNALS | ((own.c_lflag & ICANON) != 0 ? LINE_AT_A_TIME : 0) | ((own.c_lflag & ECHO) != 0 ? WITH_ECHO : 0);
	put_characters(terminal, own);
	terminal.characters[MOST_TIME] = own.c_cc[VTIME];
	terminal.characters[LEAST_COUNT] = own.c_cc[VMIN];
	return terminal;
}

std::int32_t set_terminal(const int descriptor, const Terminal &wanted)
{
	termios own{};
	if (tcgetattr(descriptor, &own) != 0) {
		return -translation::linux_error(errno);
	}
	const auto set = [](tcflag_t &flags, const tcflag_t flag, const bool is_on) { flags = is_on ? flags | flag : flags & ~flag; };
	set(own.c_iflag, ICRNL, (wanted.input & RETURN_IS_NEWLINE) != 0);
	set(own.c_oflag, OPOST, (wanted.output & PROCESSED_OUTPUT) != 0);
	set(own.c_oflag, ONLCR, (wanted.output & NEWLINE_RETURNS) != 0);
	set(own.c_lflag, ICANON, (wanted.local & LINE_AT_A_TIME) != 0);
	set(own.c_lflag, ECHO, (wanted.local & WITH_ECHO) != 0);
	own.c_cc[VTIME] = wanted.characters[MOST_TIME];
	own.c_cc[VMIN] = wanted.characters[LEAST_COUNT];
	return translation::result_of(tcsetattr(descriptor, TCSANOW, &own));
}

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
namespace detail {

// Linux's magic numbers (linux/magic.h)
constexpr std::int64_t MSDOS_MAGIC = 0x4D44;
constexpr std::int64_t TMPFS_MAGIC = 0x01021994;
constexpr std::int64_t PROC_MAGIC = 0x9FA0;
constexpr std::int64_t SOCKFS_MAGIC = 0x534F434B;
constexpr std::uint32_t QOS_NAME_LENGTH = 12;
constexpr std::uint32_t LONG_NAME_LENGTH = 255;

struct KindOf {
	std::int64_t type;
	std::string_view name;
	std::uint32_t name_length;
};

KindOf kind_of(const fs::VolumeKind kind)
{
	using namespace std::literals;
	switch (kind) {
	case fs::VolumeKind::QOS: return {FILE_SYSTEM_QOS, "qos"sv, QOS_NAME_LENGTH};
	case fs::VolumeKind::FAT16:
	case fs::VolumeKind::FAT32: return {MSDOS_MAGIC, "msdos"sv, LONG_NAME_LENGTH};
	case fs::VolumeKind::MEMORY: return {TMPFS_MAGIC, "tmpfs"sv, LONG_NAME_LENGTH};
	case fs::VolumeKind::PROGRAM: return {PROC_MAGIC, "proc"sv, LONG_NAME_LENGTH};
	default: return {TMPFS_MAGIC, "devtmpfs"sv, LONG_NAME_LENGTH};	// the devices
	}
}

// into for the volume place is on; the line on standard error says what
// was asked (asked) and the answer
std::int32_t describe_file_system(const std::string &place, const std::string_view asked, FileSystemStatus &into)
{
	fs::Space space{};
	if (!fs::space(place, space) || space.kind == fs::VolumeKind::EMPTY) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {} ({}): no such file system", asked, place);
		return -ENOENT;
	}
	const auto kind = kind_of(space.kind);
	into = FileSystemStatus{};
	into.type = kind.type;
	into.block_size = space.unit;
	into.fragment_size = space.unit;
	into.blocks = space.total;
	into.blocks_free = space.free;
	into.blocks_available = space.free;
	into.name_length = kind.name_length;
	qos::runtime::println(qos::runtime::stream::err(), "linux: {} ({}): {}, {} of {} blocks of {} free", asked, place, kind.name,
		space.free, space.total, space.unit);
	return 0;
}

} // namespace detail

std::int32_t file_system_of(const char *path, FileSystemStatus &into)
{
	return detail::describe_file_system(detail::place_of(detail::WORKING_DIRECTORY, path), std::string{"statfs "} + path, into);
}

std::int32_t file_system_of(const std::uint32_t descriptor, FileSystemStatus &into)
{
	const auto asked = "fstatfs " + std::to_string(descriptor);
	if (is_memory(static_cast<int>(descriptor)) || sockets::is_socket(descriptor)) {
		const bool is_memory_file = is_memory(static_cast<int>(descriptor));
		into = FileSystemStatus{};
		into.type = is_memory_file ? detail::TMPFS_MAGIC : detail::SOCKFS_MAGIC;
		into.block_size = qos::runtime::PAGE_SIZE;
		into.fragment_size = qos::runtime::PAGE_SIZE;
		into.name_length = detail::LONG_NAME_LENGTH;
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: {}", asked, is_memory_file ? "a memfd: tmpfs" : "a socket: sockfs");
		return 0;
	}
	const auto place = path_behind(static_cast<int>(descriptor));
	if (place.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: its path isn't known: the root's", asked);
	}
	return detail::describe_file_system(place.empty() ? std::string{"/"} : place, asked, into);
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

bool is_framebuffer(const int descriptor)
{
	return path_behind(descriptor) == framebuffer::PATH;
}

std::string path_behind(const int descriptor)
{
	const auto found = std::ranges::find(detail::opened, descriptor, &detail::Opened::descriptor);
	return found != detail::opened.end() ? found->path : std::string{};
}

std::int32_t open_at(const std::uint32_t directory, const char *path, const std::uint32_t flags, const std::uint32_t mode)
{
	const auto place = detail::place_of(directory, path);
	const int own_flags = translation::open_flags(flags);
	if (place == "/dev/tty") {	// the program's terminal: its input again
		const int descriptor = isatty(STDIN_FILENO) != 0 ? dup(STDIN_FILENO) : -1;
		if (descriptor == -1) {
			return -translation::linux_error(ENXIO);
		}
		detail::opened.push_back({descriptor, detail::inode_of(place.c_str()), place, false});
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
		const int descriptor = openat(translation::directory(directory), place.c_str(), own_flags, static_cast<int>(mode));
		if (descriptor != -1) {
			detail::opened.push_back({descriptor, detail::inode_of(place.c_str()), place, false});
			detail::mark(descriptor, (own_flags & O_CLOEXEC) != 0);
		}
		if (descriptor != -1 || errno != EISDIR) {
			return translation::result_of(descriptor);
		}
	}
	const auto descriptor = directories::open(place.c_str(), own_flags);
	if (descriptor >= 0) {
		detail::mark(descriptor, (own_flags & O_CLOEXEC) != 0);
	}
	return descriptor;
}

std::int32_t read_from(const std::uint32_t descriptor, void *into, const std::uint32_t size)
{
	if (raw_keys::is_on() && isatty(static_cast<int>(descriptor)) != 0) {
		return raw_keys::read(into, size);
	}
	return directories::is_open(static_cast<int>(descriptor)) ? -EISDIR
		: translation::result_of(read(static_cast<int>(descriptor), into, size));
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

std::int32_t write_to(const std::uint32_t descriptor, const void *from, const std::uint32_t size)
{
	if (path_behind(static_cast<int>(descriptor)) == sound::PATH) {
		return sound::write(from, size);
	}
	detail::follow_end(static_cast<int>(descriptor));
	auto written = write(static_cast<int>(descriptor), from, size);
	if (is_framebuffer(static_cast<int>(descriptor))) {
		// the module display takes a part at a time; on Linux it is one write
		while (written > 0 && static_cast<std::uint32_t>(written) < size) {
			const auto more = write(static_cast<int>(descriptor), static_cast<const char *>(from) + written, size - written);
			if (more <= 0) {
				break;
			}
			written += more;
		}
		display::show();	// such programs write a whole picture at once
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

std::int32_t close_one(const std::uint32_t descriptor)
{
	detail::forget(static_cast<int>(descriptor));
	return translation::result_of(close(static_cast<int>(descriptor)));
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
	const auto place = detail::place_of(directory, path);
	if (place == detail::program && path != detail::program) {	// /proc/self/exe
		return static_cast<std::int32_t>(place.copy(into, size));
	}
	return translation::result_of(readlinkat(translation::directory(directory), place.c_str(), into, size));
}

std::int32_t access_at(const std::uint32_t directory, const char *path, const std::uint32_t mode)
{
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
		return flags == -1 ? translation::result_of(-1) : static_cast<std::int32_t>(translation::linux_open_flags(flags));
	}
	case 4:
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
	if (is_framebuffer(static_cast<int>(descriptor))) {
		return framebuffer::control(request, argument);
	}
	if (path_behind(static_cast<int>(descriptor)) == sound::PATH) {
		return sound::control(request, argument);
	}
	if (isatty(static_cast<int>(descriptor)) == 0) {
		return -ENOTTY;
	}
	if (request >= detail::TCSETS && request <= detail::TCSETSF) {
		return detail::set_terminal(static_cast<int>(descriptor), *static_cast<const detail::Terminal *>(argument));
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
	// the directory itself, by its descriptor, or what path names
	const auto place = path[0] == '\0' && directories::is_open(descriptor) ? directories::path_of(descriptor)
		: detail::place_of(directory, path);
	if (fstatat(descriptor, place.c_str(), &status, translation::at_flags(flags)) != 0) {
		return -translation::linux_error(errno);
	}
	into = Statx{};
	into.mask = detail::BASIC_STATUS;
	into.block_size = static_cast<std::uint32_t>(status.st_blksize);
	into.links = static_cast<std::uint32_t>(status.st_nlink);
	into.user = static_cast<std::uint32_t>(status.st_uid);
	into.group = static_cast<std::uint32_t>(status.st_gid);
	// Linux's values. QOS's C library gives files and directories no write
	// bits; here every file is root's, who may write it (QOS itself says no
	// where it may not): editors take a file without them for read-only
	const bool is_writable_kind = S_ISREG(status.st_mode) || S_ISDIR(status.st_mode);
	into.mode = static_cast<std::uint16_t>(status.st_mode | (is_writable_kind ? S_IWUSR : 0));
	into.inode = place.empty() ? detail::inode_of(descriptor) : detail::inode_of(place.c_str());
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
