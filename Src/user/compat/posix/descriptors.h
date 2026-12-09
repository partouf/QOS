#pragma once

// The descriptor table: a program's open descriptors, each of one kind
// (a standard stream, a file, a socket), which says what read, write,
// close, ... do on it. The kinds live in their own files (files.cpp,
// sockets.cpp) with their own state, indexed by the descriptor; this table
// only hands out numbers and dispatches, so a program that never makes a
// socket doesn't link the socket code (or its module, netsockets).
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <span>

namespace qos::posix::descriptors {

constexpr int STANDARD_COUNT = 3;	// 0, 1, 2
constexpr int DESCRIPTOR_COUNT = STANDARD_COUNT + FOPEN_MAX;

// What one kind does; seek nullptr: not seekable (ESPIPE)
struct Operations {
	ssize_t (*read)(int fd, std::span<char> into);
	ssize_t (*write)(int fd, std::span<const char> from);
	int (*close)(int fd);	// the table releases the number after it
	off_t (*seek)(int fd, off_t offset, int whence);
	int (*status)(int fd, struct stat *status);
	int (*access_mode)(int fd);	// F_GETFL's O_RDONLY, O_WRONLY or O_RDWR (and O_APPEND)
	short (*readiness)(int fd, short events);	// poll's revents now, without waiting
	bool is_terminal;
};

// The lowest free number from STANDARD_COUNT on, now of that kind; -1
// (errno EMFILE) if the table is full
int allocate(const Operations &operations);

// The number free again (not the standard ones)
void release(int fd);

// The kind of fd, nullptr if it isn't open
const Operations *operations_of(int fd);

// O_NONBLOCK, kept here for every kind (fcntl F_SETFL, SOCK_NONBLOCK)
bool is_nonblocking(int fd);
void set_nonblocking(int fd, bool is_nonblocking);

// errno = error; -1
int failed(int error);

} // namespace qos::posix::descriptors
