#pragma once
// The arguments of the file programs of sbin: options first ("-p", "-f",
// letters together as "-pf"), "--" ending them, then the operands
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace filetools {

struct Command {
	std::string options;	// the letters given
	std::vector<std::string_view> operands;

	bool has(char option) const;
};

// The program's arguments as a Command; nothing if an option isn't one of
// known's letters
std::optional<Command> command(std::string_view known);

} // namespace filetools
