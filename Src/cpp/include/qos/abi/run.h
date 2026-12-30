#pragma once

// Starting programs from programs (Docs/StartingPrograms.md): the request of
// the system call RUN and the answers of RUN and STATUS (qos/abi/syscall.h).
// Plain C++, shared by QKernel and programs.
//
// RUN tries once: either the program has started (RUN_STARTED, its number
// written through RUN's second argument) or an error comes back at once;
// the kernel neither retries nor waits for a free processor. The new
// program takes the caller's resource limits (qos/abi/limits.h) and, for
// each standard stream the request names no file for, the caller's stream
// (the same terminal, or the same file at one shared position).

#include <cstdint>

namespace qos::run {

// Where the program may run (Docs/Cooperative.md); always given. The same
// values as programs::Sharing (qos/modules/programs.h)
enum class Sharing : std::uint32_t {
	OWN_CORE = 0,	// a core of its own (one that isn't shared)
	ALLOWED = 1,	// a shared core first, else a core of its own
	ONLY = 2,	// only a shared core
};

// Request::flags
constexpr std::uint32_t APPEND = 1u << 0;	// out and err named here: written at the file's end, else from its start
constexpr std::uint32_t AS_USER = 1u << 1;	// the request is a UserRequest: the program runs as that user, not as the caller's (only for clearances 0 to 2)

// Read only: the kernel copies it before it uses it
struct Request {
	const char *path;		// "bin/ls"
	std::uint32_t path_length;
	const char *arguments;		// each followed by a '\0': "-l\0etc\0"
	std::uint32_t arguments_length;
	const char *in;			// a file (it must exist), or empty: the caller's
	std::uint32_t in_length;
	const char *out;
	std::uint32_t out_length;
	const char *err;
	std::uint32_t err_length;
	Sharing sharing;
	std::uint32_t flags;
	std::uint32_t clearance;		// the clearance it runs with: the caller's or a higher number (less privilege), or CALLERS_CLEARANCE
	std::uint32_t terminal;		// the terminal (0-7) the streams named by no file lead to, or CALLERS_STREAMS; only for clearances 0 to 2 (a terminal's input is what is typed there), or a remote one the caller made (channels::open_remote)
};
static_assert(sizeof(Request) == (sizeof(void *) == 8 ? 96 : 56));	// 64-bit: 8-byte pointers, aligned

// With AS_USER in request.flags
struct UserRequest {
	Request request;
	std::uint32_t uid;
	std::uint32_t gid;
	const std::uint32_t *groups;	// the gids of the further groups
	std::uint32_t group_count;
};

constexpr std::uint32_t NO_ID = 0xFFFFFFFF;	// no uid or gid (as userenv::NO_ID)

// END's answer (qos/abi/syscall.h)
enum class EndResult : std::uint32_t {
	ENDING,		// it and the programs started from it end at their next call into the kernel, or at once in ring 3 (an interrupt to their core)
	NO_PROGRAM,	// none runs with that number
	NOT_ALLOWED,	// the caller didn't start it, nor any program it was started from, and isn't a daemon (clearances 0 to 2) of its clearance or a more privileged one
};

// COPY_PROGRAM's answer if there is no copy: this plus the Result
constexpr std::uint32_t NO_COPY = 0x80000000;

constexpr std::uint32_t CALLERS_CLEARANCE = 0xFFFFFFFF;	// Request::clearance: the caller's
constexpr std::uint32_t CALLERS_STREAMS = 0xFFFFFFFF;	// Request::terminal: none, the caller's streams

// bytes of arguments: most of the loader's room (qos::arguments::MAX_BYTES,
// which the name, the lists and the block share with them)
constexpr std::uint32_t MAX_ARGUMENTS = 3072;

// RUN's answer
enum class Result : std::uint32_t {
	STARTED = 0,
	INVALID,		// the request: a pointer outside the caller, a length too big, an unknown sharing or flag, a clearance of more privilege than the caller's, a terminal that isn't the caller's to use, a user from a caller that may give none (AS_USER)
	NO_FILE,		// no such program file
	NOT_EXECUTABLE,
	NOT_A_PROGRAM,		// not a valid program (or no memory to load it)
	ARGUMENTS_TOO_BIG,	// with the name more than fits on its stack, more than MAX_ARGUMENTS bytes or more than qos::arguments::MAX_COUNT
	READ_FAILED,		// the file couldn't be read
	NO_LIBRARY,		// a shared library it needs isn't there
	UNRESOLVED_IMPORT,	// an import no module exports
	NO_CORE,		// no processor (or place on a shared one) for it now
	LIST_FULL,		// no memory for an entry in QKernel's list of programs
	NO_MEMORY,
	STREAMS,		// a named file couldn't be connected, or the caller's streams not taken over
	NOT_FOR_QOS,		// an ELF program without QOS's note (qos/abi/program_note.h): another system's, or built before there was one
	OTHER_SYSTEM_CALLS,	// built for another version of the system calls (syscall::VERSION): build it again
	LINUX_PROGRAM,		// as far as it says so (qos/kernel/program_identity.h)
	OTHER_PROCESSOR,	// not for the kind of processor QKernel is built for (x86-64 or i386)
	OVER_LIMIT,		// COPY_PROGRAM: the caller's family runs as many programs as its limit PROGRAMS allows (qos/abi/limits.h)
};

// STATUS's answer
enum class Status : std::uint32_t {
	RUNNING = 0,
	ENDED = 1,		// its exit code written
	NO_PROGRAM = 2,		// not a number QKernel's list holds (never started, or its place reused)
};

} // namespace qos::run
