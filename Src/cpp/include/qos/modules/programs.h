#pragma once

// The interface of QKernel's module programs (Src/cpp/kernel/programs_module.cpp,
// kernel side qos/kernel/programs.h): what modules need to know about the
// programs they serve. Plain C++: it needs nothing from QOS. For modules
// only; QKernel registers it before it loads any module, and a module links
// against Output/libprograms.so.
//
// programs::run starts a program (the module startup runs the boot
// sequence with it):
//
//   programs::run("bin/ls"sv, {"etc"sv});
//   programs::run("bin/cat"sv, {}, {.in = "etc/motd.txt"sv});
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

// The topic (modules only): kind ENDED, key = the program's number, when
// its address space is gone
constexpr std::string_view TOPIC = "kernel.programs";
constexpr std::uint32_t ENDED = 1;

constexpr std::uint32_t NONE = 0;	// no program

// programs::current() -> the number of the program running now (also
// while one of its module calls runs), NONE if none
std::uint32_t current();

constexpr std::uint32_t FAILED = 0xFFFFFFFF;	// run(): the program didn't run

// programs::run(name, arguments, redirect, append) -> runs the program name
// (a boot file, "bin/ls") in ring 3 until it exits and returns its exit
// code, FAILED if it couldn't run (QKernel prints why). arguments: each
// text followed by a '\0' (empty: none); redirect: empty, or three paths
// each followed by a '\0' (in, out, err; an empty one: the default) for
// its standard streams; append: OUT and ERR write at the file's end, else
// from its start. Not from a program's module call (programs don't nest
// yet: FAILED). Call the overload below.
std::uint32_t run(std::string_view name, std::span<const char> arguments, std::span<const char> redirect, bool append);

// Where the standard streams lead: a file path per channel, empty for the
// default (the screen; for in: nothing)
struct Redirect {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = true;
};

constexpr std::uint32_t RUN_ARGUMENT_BYTES = 1024;	// what the overload below packs
constexpr std::uint32_t RUN_REDIRECT_BYTES = 256;

inline std::uint32_t run(const std::string_view name, const std::initializer_list<std::string_view> arguments = {},
	const Redirect &redirect = {})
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
	return programs::run(name, std::span<const char>{packed_arguments, argument_bytes},
		std::span<const char>{packed_redirect, redirect_bytes}, redirect.append);
}

} // namespace programs
