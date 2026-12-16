// The commands the shell carries out itself, before looking for a program
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace sh::builtins {

enum class Outcome {
	CONTINUE,	// read the next command
	EXIT,		// end the shell
};

// What a builtin did: go on or end, and its status ($?; for EXIT the
// shell's exit code)
struct Result {
	Outcome outcome;
	std::uint32_t status;
};

struct Builtin {
	std::string_view name;
	Result (*run)(std::span<const std::string_view> arguments);
	std::string_view usage;	// for help
};

// What sh is started with to carry out one builtin, the arguments after it
// (for a builtin in a pipeline or with its output in a file), and end with
// its status
constexpr std::string_view ONE_BUILTIN = "--builtin";

// The builtin called name, nullptr if there is none
const Builtin *find(std::string_view name);

} // namespace sh::builtins
