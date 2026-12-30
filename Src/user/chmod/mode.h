#pragma once
// chmod's MODE: octal ("755") or symbolic ("u+x,go-w", "=rx")
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace chmod::mode {

enum class Operation { ADD, REMOVE, SET };

// One action of MODE: "u+x", "go=r"
struct Action {
	Operation operation;
	std::uint32_t who;	// the bits it is about: 04700 for u, 02070 g, 01007 o
	std::uint32_t bits;	// for everyone, those of who count: 0111 for x
	bool has_x_if_executable;	// X
};

struct Mode {
	std::vector<Action> actions;	// symbolic
	std::optional<std::uint32_t> octal;
	bool keeps_set_group;		// octal, of a directory: "755" leaves it, "0755" doesn't
};

std::optional<Mode> parse(std::string_view text);

// What mode makes of old; keeps_one_flag: the place only keeps "executable",
// so any of u, g and o means all
std::uint32_t applied(const Mode &mode, std::uint32_t old, bool is_directory, bool keeps_one_flag);

} // namespace chmod::mode
