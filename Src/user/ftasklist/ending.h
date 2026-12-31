#pragma once
// Ending a program: by ftasklist itself where QKernel allows that, else
// with sudo, which asks for the passphrase on the terminal
// (Docs/TasklistKill.md)

#include <cstdint>
#include <string>
#include <string_view>

namespace ftasklist::ending {

struct Outcome {
	std::string message;	// for the page
	bool has_used_terminal;	// the page has to be drawn on a cleared terminal again
};

// End the program number (command: how to call it) and what it started.
// modes: the terminal's, for while sudo runs and it is no page
Outcome end(std::uint32_t number, std::string_view command, std::uint32_t modes);

} // namespace ftasklist::ending
