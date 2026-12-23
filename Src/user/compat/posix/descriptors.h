#pragma once

// The descriptor table: a program's descriptors, and the open files they
// lead to (Unix's two layers). An open file is of one kind (a standard
// stream, a file, a socket, a pipe's end), which says what read, write,
// close, ... do on it; dup and dup2 make more descriptors lead to the same
// one, which shares its position and modes, and only the last close ends
// it. The kinds live in their own files (files.cpp, sockets.cpp) with
// their own state, indexed by the open file; this table only hands out
// numbers and dispatches, so a program that never makes a socket doesn't
// link the socket code (or its module, netsockets).
#include "qos/modules/netsockets.h"

#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace qos::posix::descriptors {

constexpr int STANDARD_COUNT = 3;	// 0, 1, 2

// How many descriptors the program may have: RLIMIT_NOFILE's current value
// (the tables grow as they are used, per_file.h). Open files are numbered
// below limit() + STANDARD_COUNT.
int limit();

// An open file's number: what the kinds get and index their state with. A
// type of its own, as it isn't the program's number once there are copies.
// 0 to 2 are the standard streams, whatever descriptors lead to them.
enum class OpenFile : int {
	NONE = -1,
};
constexpr std::size_t index_of(const OpenFile file) { return static_cast<std::size_t>(file); }

// Whose wait sees a change of what Operations::wait_on names
enum class WaitThrough : std::uint8_t {
	NOTHING,	// nothing tells: poll asks again after a rest
	NETSOCKETS,	// netsockets::wait
	FS,		// fs::wait_sockets (local sockets)
};

// What one kind does; seek nullptr: not seekable (ESPIPE)
struct Operations {
	ssize_t (*read)(OpenFile file, std::span<char> into);
	ssize_t (*write)(OpenFile file, std::span<const char> from);
	int (*close)(OpenFile file);	// with the last descriptor; the table releases the number after it
	off_t (*seek)(OpenFile file, off_t offset, int whence);
	int (*status)(OpenFile file, struct stat *status);
	int (*access_mode)(OpenFile file);	// F_GETFL's O_RDONLY, O_WRONLY or O_RDWR (and O_APPEND)
	short (*readiness)(OpenFile file, short events);	// poll's revents now, without waiting
	bool (*is_terminal)(OpenFile file);	// nullptr: never one
	// What to wait on until readiness may change (poll: readiness.h), for
	// events, and whose wait that is (nullptr: NOTHING)
	WaitThrough (*wait_on)(OpenFile file, short events, ::sockets::WaitFor &target);
};

// The lowest free descriptor, leading to a new open file of that kind; -1
// (errno EMFILE) if there is none below limit(), ENOMEM if there is no
// memory for the tables
int allocate(const Operations &operations);

// The descriptor free again, and its open file with it (only one that
// allocate just made: nothing is closed)
void release(int fd);

// The open file fd leads to, NONE if it isn't open
OpenFile open_file_of(int fd);

// Its kind, nullptr for NONE
const Operations *operations_of(OpenFile file);
const Operations *operations_of(int fd);

// How many reads and writes went to it through read and write (readv,
// writev) since it was opened, wrapping around: epoll's EPOLLET takes one
// after a report as the program having taken what was there
std::uint32_t uses_of(OpenFile file);

// O_NONBLOCK, kept here for every kind (fcntl F_SETFL, SOCK_NONBLOCK)
bool is_nonblocking(OpenFile file);
void set_nonblocking(OpenFile file, bool is_nonblocking);

// errno = error; -1
int failed(int error);

// What file locks (files/file_locks.cpp) do when a descriptor of file goes
// (close, dup2), before the file is ended if it was its last: set at their
// first use, so that a program without locks doesn't link them
using Closing = void (*)(OpenFile file, bool is_last);
void on_closing(Closing closing);

} // namespace qos::posix::descriptors
