#pragma once

// A program's resource limits: what getrlimit / setrlimit / prlimit (POSIX
// <sys/resource.h>, the RLIMIT_* of picolibc) report and set, one Limit
// per resource, with QOS's defaults: what QKernel and the runtime give a
// program now. Plain C++, shared by QKernel (which keeps them per program,
// qos::program::Program) and programs (the system call LIMITS,
// qos/abi/syscall.h, under libposix's prlimit). In the units of rlimit:
// bytes, seconds, files.
//
// Enforced: DATA (the heap and the program's files in /tmp together:
// GROW_HEAP and writes to /tmp refuse to grow past it) and STACK
// (the stack a program is loaded with; changing it changes nothing for a
// program already running, as in POSIX). A program that copies itself
// (COPY_PROGRAM) is checked against PROGRAMS, and its memory, which the copy
// takes as much of again, against DATA and ADDRESS_SPACE; the copy gets its
// limits. A new thread (threads::start) is checked against THREADS. The
// others are only kept and reported.

#include <cstdint>

namespace qos::limits {

// No limit: RLIM_INFINITY of picolibc's <sys/resource.h>
constexpr std::uint64_t UNLIMITED = 0x7FFFFFFFFFFFFFFF;

struct Limit {
	std::uint64_t current;	// rlim_cur, the soft limit: what is enforced
	std::uint64_t maximum;	// rlim_max, the hard limit: how far current may be raised
};

struct Limits {
	Limit cpu{UNLIMITED, UNLIMITED};	// RLIMIT_CPU: seconds of processor time
	Limit file_size{UNLIMITED, UNLIMITED};	// RLIMIT_FSIZE: bytes a file may grow to
	Limit data{0xB0000000, 0xB0000000};	// RLIMIT_DATA: heap bytes (qos::program::HEAP_START to HEAP_END) and /tmp's
	// RLIMIT_STACK: bytes, mapped below qos::program::STACK_TOP when the
	// program is loaded (all of it: hence not Linux's 8MB, which is the
	// maximum)
	Limit stack{1024 * 1024, 8 * 1024 * 1024};
	Limit core{0, 0};	// RLIMIT_CORE: no core dumps
	Limit open_files{1024, 1048576};	// RLIMIT_NOFILE: as Linux's defaults (libposix's tables grow to it: per_file.h)
	// RLIMIT_AS: in 32-bit the user range (qos::paging::USER_START to USER_END)
#if defined(__x86_64__)
	Limit address_space{UNLIMITED, UNLIMITED};
#else
	Limit address_space{0xDFC00000, 0xDFC00000};
#endif
	// RLIMIT_NPROC: running programs of one family (those that descend from
	// the same first one, itself included) with which one of them may still
	// make a copy of itself
	Limit programs{64, 256};
	// RLIMIT_NTHR (NetBSD's name; Linux counts threads in RLIMIT_NPROC):
	// threads a program runs at once, its first included
	Limit threads{UNLIMITED, UNLIMITED};
};

constexpr Limits DEFAULTS{};

// The resources, numbered as RLIMIT_* in picolibc's <sys/resource.h>
enum Resource : std::uint32_t {
	CPU = 0,
	FILE_SIZE = 1,
	DATA = 2,
	STACK = 3,
	CORE = 4,
	OPEN_FILES = 5,
	ADDRESS_SPACE = 6,
	PROGRAMS = 7,
	THREADS = 8,
	RESOURCE_COUNT = 9,
};

// What the system call LIMITS reads and writes (prlimit's arguments)
struct Request {
	std::uint32_t program;	// its number (qos/modules/programs.h); 0: the caller
	std::uint32_t resource;	// a Resource
	std::uint32_t has_new_limit;	// 1: set new_limit, 0: only read
	std::uint32_t reserved;	// 0
	Limit new_limit;
	Limit old_limit;	// written by the kernel: the limit before
};
static_assert(sizeof(Request) == 48);

// LIMITS' answer
enum Result : std::uint32_t {
	OK = 0,
	BAD_RESOURCE = 1,	// not a Resource (EINVAL)
	BAD_LIMIT = 2,	// new_limit.current above new_limit.maximum (EINVAL)
	NOT_ALLOWED = 3,	// new_limit.maximum above the maximum it has, or another program's limits the caller may not change (EPERM)
	NO_SUCH_PROGRAM = 4,	// no running program has that number (ESRCH)
	BAD_REQUEST = 5,	// the request isn't in the caller's memory (EFAULT)
};

} // namespace qos::limits
