#include "command.h"

#include "qos/runtime/program.h"

namespace filetools {

bool Command::has(const char option) const
{
	return options.find(option) != std::string::npos;
}

std::optional<Command> command(const std::string_view known)
{
	Command result;
	bool are_options_over = false;
	for (const std::string_view argument : qos::runtime::arguments()) {
		if (are_options_over || !argument.starts_with('-') || argument == "-") {
			are_options_over = true;
			result.operands.push_back(argument);
			continue;
		}
		if (argument == "--") {
			are_options_over = true;
			continue;
		}
		for (const char letter : argument.substr(1)) {
			if (known.find(letter) == std::string_view::npos) {
				return std::nullopt;
			}
			result.options += letter;
		}
	}
	return result;
}

} // namespace filetools
