#pragma once

// The interface of QKernel's module programs (Src/cpp/kernel/modules/programs_module.cpp,
// kernel side qos/kernel/programs.h): what modules need to know about the
// programs they serve. Plain C++: it needs nothing from QOS. For modules
// only; QKernel registers it before it loads any module, and a module links
// against Output/libprograms.so.
//
// programs::run starts a program (the module startup runs the boot
// sequence with it). Programs run on the other processors (APs), never on
// the boot processor, where the kernel runs; the first parameter says what
// to do when none is free:
//
//   programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/ls"sv, {"etc"sv});
//   programs::run(programs::IfNoFreeCore::DONT_RUN, "bin/cat"sv, {}, {.in = "etc/motd.txt"sv});
//
// Every program has a number, 1, 2, ... in the order they are loaded, never
// reused. A module that keeps something per program (the module channels:
// where its standard streams lead) asks programs::current() whose call it
// is serving, and subscribes to TOPIC to learn when a program ends:
//
//   mailbox = events::new_mailbox();
//   events::subscribe(mailbox, events::find_topic(programs::TOPIC), events::ANY);
//   ... later, in an export:
//   while (events::receive(mailbox, event)) {
//       if (event.kind == programs::ENDED) { forget event.key }
//   }

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>

namespace programs {

// The topic (modules only): kind ENDED, key = the program's number, data[0]
// = its exit code (FAILED for one that was loaded but never ran), when it
// has exited
constexpr std::string_view TOPIC = "kernel.programs";
constexpr std::uint32_t ENDED = 1;

constexpr std::uint32_t NONE = 0;	// no program

// programs::current() -> the number of the program running now (also
// while one of its module calls runs), NONE if none
std::uint32_t current();

// The clearances programs run in and files belong to: 0 the highest privilege,
// up to CLEARANCE_LOWEST (the QOS format's FileEntry::clearance, qos/storage/fs.h,
// has the same values; Docs/FileSys.txt). A program of clearance c may change
// only files of clearance c and higher (the module fs).
constexpr std::uint32_t CLEARANCE_SYSTEM = 0;		// wheel/root: the kernel's files
constexpr std::uint32_t CLEARANCE_MODULES = 1;		// mods/
constexpr std::uint32_t CLEARANCE_DAEMONS = 2;		// the daemons in sbin/
constexpr std::uint32_t CLEARANCE_PRIVILEGED_USERS = 3;	// may change partition tables and write volumes (ata: sbin/fdisk, sbin/mkfs)
constexpr std::uint32_t CLEARANCE_USERS = 4;		// the other programs; bin, test, lib, etc
constexpr std::uint32_t CLEARANCE_LOWEST = 9;

// programs::clearance(program) -> the clearance the program runs with (set when it
// was started; one started by another has its clearance): CLEARANCE_SYSTEM for
// NONE (the kernel, a module on its own), CLEARANCE_LOWEST for a number that
// runs no program. Open to programs (it only reads, as info; sbin/sudod
// checks it before it ends a program for `sudo kill`).
std::uint32_t clearance(std::uint32_t program);
// Its name before, deprecated: for programs built with it
std::uint32_t group(std::uint32_t program);

// programs::user(program, out, groups) -> whose the running program with this
// number is: fills a User (out exactly sizeof(User) bytes), and as many gids
// of its further groups as groups has room for; false if none runs with it.
// Given when it was started (its starter's, or by a daemon: run::AS_USER),
// never changed while it runs; 0, 0 and no groups for NONE. Names for the
// numbers: qos/modules/userenv.h. Open to programs. Call the overload below.
struct User {
	std::uint32_t uid;
	std::uint32_t gid;
	std::uint32_t group_count;	// the further groups, however many fitted
};
[[nodiscard]] bool user(std::uint32_t program, std::span<char> out, std::span<char> groups);

// programs::parent(program) -> the number of the program that started the
// running program with this number (the system call RUN); NONE if none
// did (a module started it: startup, the kernel) or no program runs with
// that number. Modules only.
std::uint32_t parent(std::uint32_t program);

// programs::family(program) -> the number of the first program the running
// program with this number descends from (through RUN and copies; itself if
// no program started it): what programs that work together have in common.
// NONE if no program runs with that number. Modules only.
std::uint32_t family(std::uint32_t program);

constexpr std::uint32_t FAILED = 0xFFFFFFFF;	// run(): the program didn't start

// What run() does when no AP is free to run the program on (every one runs
// a program). Without any AP (one processor) no program runs: FAILED either way.
enum class IfNoFreeCore : std::uint32_t {
	DONT_RUN = 0,	// return FAILED without running it
	WAIT = 1,	// wait until an AP is free, then start it there
};

// programs::run(if_no_free_core, name, arguments, redirect, append) ->
// starts the program name (a file on the disk, "bin/ls") in ring 3 on a free AP
// and returns its number right away, without waiting for it; FAILED if it
// couldn't start (QKernel prints why). When it exits, QKernel prints its
// exit code and ENDED goes out on TOPIC. if_no_free_core: an IfNoFreeCore
// as a number. arguments: each text followed by a
// '\0' (empty: none); redirect: empty, or three paths each followed by a
// '\0' (in, out, err; an empty one: the default) for its standard streams;
// streams: the terminal (bits 0-7) the channels without a path lead to (a
// terminal of the module channels, channels::attach_terminal: IN then
// reads the keyboard), NO_TERMINAL for the default; and APPEND: OUT and ERR
// write at the file's end, else from its start; the Sharing (bits 9-10,
// SHARING_SHIFT): where it may run; and the clearance it runs with (bits 12-15,
// CLEARANCE_SHIFT, at most CLEARANCE_LOWEST) (one word: an export takes at most 8). Only on the boot processor (not from a program's module call:
// FAILED). Call the overload below.
std::uint32_t run(std::uint32_t if_no_free_core, std::string_view name, std::span<const char> arguments,
	std::span<const char> redirect, std::uint32_t streams);

constexpr std::uint32_t NO_TERMINAL = 0xFF;
constexpr std::uint32_t TERMINAL_BITS = 0xFF;
constexpr std::uint32_t APPEND = 1u << 8;
constexpr std::uint32_t SHARING_SHIFT = 9;
constexpr std::uint32_t SHARING_BITS = 3u << SHARING_SHIFT;
constexpr std::uint32_t CLEARANCE_SHIFT = 12;
constexpr std::uint32_t CLEARANCE_BITS = 0xFu << CLEARANCE_SHIFT;

// Where a program may run (Docs/Cooperative.md): shared cores are chosen by
// the module startup (cpus::share)
enum class Sharing : std::uint32_t {
	OWN_CORE = 0,	// only a core of its own (one that isn't shared): the default
	ALLOWED = 1,	// a shared core first, else a core of its own
	ONLY = 2,	// only a shared core: without one it doesn't run
};

// Where the standard streams lead: a file path per channel, empty for
// terminal, or without one the default (OUT and ERR: terminal 0, IN:
// nothing)
struct Redirect {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = true;
	std::uint32_t terminal = NO_TERMINAL;
	Sharing sharing = Sharing::OWN_CORE;
	std::uint32_t clearance = CLEARANCE_USERS;	// the clearance it runs with
};

// The programs QKernel knows (started with run(): running, or ended and
// kept for their exit code), for listing (bin/tasklist). Info::state:
constexpr std::uint32_t INFO_RUNNING = 1;
constexpr std::uint32_t INFO_ENDED = 2;	// exited: its exit code is kept

constexpr std::uint32_t INFO_NAME = 48;
struct Info {
	std::uint32_t number;		// as run() returned it
	std::uint32_t state;		// INFO_RUNNING or INFO_ENDED
	std::uint32_t cpu;		// where it runs or ran
	std::uint32_t exit_code;	// once ENDED
	std::uint64_t cycles;		// CPU time: TSC cycles it ran (its core not halted)
	std::uint32_t heap_bytes;	// its heap (malloc's memory)
	std::uint32_t memory_bytes;	// all its own pages: code and data, stack, library data, heap (at most 4GB - 4KB: more isn't said)
	std::uint32_t shared_bytes;	// shared pages it uses (libraries' code and constants)
	std::uint32_t stack_bytes;	// its stack's pages
	std::uint32_t name_length;
	char name[INFO_NAME];		// its path, "bin/lua"
	constexpr std::string_view name_view() const
	{
		return {name, name_length < sizeof(name) ? name_length : sizeof(name)};
	}
};
static_assert(sizeof(Info) == (sizeof(void *) == 8 ? 96 : 92));	// cycles aligned to 8 in 64-bit code

// programs::info(index, out) -> fills an Info (out exactly sizeof(Info)
// bytes) for place index in QKernel's list (0, 1, ...: not the program
// numbers); false past the last place, or for a place that holds none
// (keep going: places are reused). Open to programs. Call the overload below.
[[nodiscard]] bool info(std::uint32_t index, std::span<char> out);
// programs::places() -> the places in the list now: info's indices are
// below it (the list grows as more programs run at once, never shrinks).
// Open to programs.
[[nodiscard]] std::uint32_t places();

// programs::origin(program, out) -> what the program with that number is and
// where it came from, as long as it is in the list (also once it ended):
// fills an Origin (out exactly sizeof(Origin) bytes); false if it isn't.
// Open to programs: an argument is no place for a password. Call the
// overload below.
constexpr std::uint32_t COMMAND_LENGTH = 128;
struct Origin {
	std::uint32_t parent;		// the program that started it, NONE if none did (it may have ended)
	std::uint32_t is_copy;		// 1: a copy of parent (fork) that still runs the same
	std::uint32_t command_length;
	char command[COMMAND_LENGTH];	// its path and arguments with a ' ' between, cut off at the end; printable ASCII
	constexpr std::string_view command_view() const
	{
		return {command, command_length < sizeof(command) ? command_length : sizeof(command)};
	}
};
static_assert(sizeof(Origin) == 140);
[[nodiscard]] bool origin(std::uint32_t program, std::span<char> out);

// programs::processors(program, out) -> the processors the program's threads
// ran on (its first included), as long as it is in the list (also once it
// ended): out[cpu] 1 if one did, else 0, for every processor (out exactly
// cpus::count() bytes); false if out has another size or no program has
// that number. Open to programs (data/bin/perfstat counts there).
[[nodiscard]] bool processors(std::uint32_t program, std::span<char> out);

// programs::set_command(command): what the calling program runs from now on,
// for origin: bin/linux, whose program changes with exec
void set_command(std::string_view command);

// programs::drop_jit() -> the calling program, signed for
// memory writable and executable at once (PROTECT_PAGES' WRITABLE_CODE),
// may have none from now on, and what it had is only writable: bin/linux,
// before it runs a Linux program not signed for it. True also if it wasn't
// signed for it; false, with nothing changed, while it has threads. Open
// to programs.
[[nodiscard]] bool drop_jit();

constexpr std::uint32_t RUN_ARGUMENT_BYTES = 1024;	// what the overload below packs
constexpr std::uint32_t RUN_REDIRECT_BYTES = 256;

inline std::uint32_t run(const IfNoFreeCore if_no_free_core, const std::string_view name,
	const std::initializer_list<std::string_view> arguments = {}, const Redirect &redirect = {})
{
	char packed_arguments[RUN_ARGUMENT_BYTES];
	std::uint32_t argument_bytes = 0;
	for (const auto argument : arguments) {
		if (argument_bytes + argument.size() + 1 > sizeof(packed_arguments)) {
			return FAILED;
		}
		for (const char c : argument) {
			packed_arguments[argument_bytes++] = c;
		}
		packed_arguments[argument_bytes++] = '\0';
	}
	char packed_redirect[RUN_REDIRECT_BYTES];
	std::uint32_t redirect_bytes = 0;
	if (!redirect.in.empty() || !redirect.out.empty() || !redirect.err.empty()) {
		for (const auto path : {redirect.in, redirect.out, redirect.err}) {
			if (redirect_bytes + path.size() + 1 > sizeof(packed_redirect)) {
				return FAILED;
			}
			for (const char c : path) {
				packed_redirect[redirect_bytes++] = c;
			}
			packed_redirect[redirect_bytes++] = '\0';
		}
	}
	return programs::run(static_cast<std::uint32_t>(if_no_free_core), name, std::span<const char>{packed_arguments, argument_bytes},
		std::span<const char>{packed_redirect, redirect_bytes},
		(redirect.terminal & TERMINAL_BITS) | (redirect.append ? APPEND : 0) | (static_cast<std::uint32_t>(redirect.sharing) << SHARING_SHIFT & SHARING_BITS)
		| (redirect.clearance << CLEARANCE_SHIFT & CLEARANCE_BITS));
}

[[nodiscard]] inline bool info(const std::uint32_t index, Info &info)
{
	return programs::info(index, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

[[nodiscard]] inline bool user(const std::uint32_t program, User &user, const std::span<std::uint32_t> groups = {})
{
	return programs::user(program, std::span<char>{reinterpret_cast<char *>(&user), sizeof(user)},
		std::span<char>{reinterpret_cast<char *>(groups.data()), groups.size_bytes()});
}

[[nodiscard]] inline bool origin(const std::uint32_t program, Origin &origin)
{
	return programs::origin(program, std::span<char>{reinterpret_cast<char *>(&origin), sizeof(origin)});
}

} // namespace programs
