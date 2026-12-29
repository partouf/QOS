// chmod MODE FILE...: whether each file is a program that may be run (the
// paths from the working directory). QOS keeps one permission per file,
// the executable flag (fs::EXECUTABLE), so only MODE's execute bits count:
// symbolic, comma-separated clauses as "+x", "a-x", "u+x,go-w" or "=rx"
// (who-parts accepted, any of them means the one flag; r, w, s and t
// accepted and ignored; X: x only if the file is executable already), or
// octal ("755", "0644"): executable if any execute bit is set, else not.
// The module flag stays as it is. A directory has no flags: accepted as it
// is. Whether a file may be changed follows fs's clearances (fs::set_flags).
// Exits with 0, 1 if one wasn't changed, 2 for wrong arguments.
#include "../filetools/refusal.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chmod::detail {

constexpr std::string_view PROGRAM = "chmod";
constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

int usage()
{
	qos::runtime::print(qos::runtime::stream::err(),
		"usage: chmod MODE FILE...\n"
		"  MODE: [ugoa]*(+|-|=)[rwxXst]*[,...] or octal (755); only x counts\n"
		"  (QOS files have one flag, executable); r, w, s and t are ignored\n");
	return WRONG_ARGUMENTS;
}

enum class Operation { ADD, REMOVE, SET };

// One action of MODE: "+x", "-x", "=r"
struct Action {
	Operation operation;
	bool has_x;
	bool has_x_if_executable;	// X
};

std::optional<std::vector<Action>> octal_mode(const std::string_view mode)
{
	constexpr std::size_t MOST_DIGITS = 4;
	constexpr unsigned EXECUTE_BITS = 0111;
	if (mode.empty() || mode.size() > MOST_DIGITS) {
		return std::nullopt;
	}
	unsigned value = 0;
	for (const char digit : mode) {
		if (digit < '0' || digit > '7') {
			return std::nullopt;
		}
		value = value * 8 + static_cast<unsigned>(digit - '0');
	}
	return std::vector<Action>{{Operation::SET, (value & EXECUTE_BITS) != 0, false}};
}

std::optional<Operation> operation_of(const char letter)
{
	switch (letter) {
	case '+': return Operation::ADD;
	case '-': return Operation::REMOVE;
	case '=': return Operation::SET;
	default: return std::nullopt;
	}
}

// One clause: who-part, then one or more operations, each with its letters
bool add_clause(const std::string_view clause, std::vector<Action> &actions)
{
	constexpr std::string_view WHO = "ugoa";
	constexpr std::string_view IGNORED_PERMISSIONS = "rwst";
	std::size_t at = clause.find_first_not_of(WHO);
	if (at == std::string_view::npos) {
		return false;
	}
	while (at < clause.size()) {
		const auto operation = operation_of(clause[at++]);
		if (!operation) {
			return false;
		}
		Action action{*operation, false, false};
		for (; at < clause.size() && !operation_of(clause[at]); ++at) {
			const char letter = clause[at];
			if (letter == 'x') {
				action.has_x = true;
			} else if (letter == 'X') {
				action.has_x_if_executable = true;
			} else if (IGNORED_PERMISSIONS.find(letter) == std::string_view::npos) {
				return false;
			}
		}
		actions.push_back(action);
	}
	return true;
}

std::optional<std::vector<Action>> symbolic_mode(const std::string_view mode)
{
	std::vector<Action> actions;
	for (std::size_t start = 0; start <= mode.size();) {
		const auto comma = mode.find(',', start);
		const auto end = comma == std::string_view::npos ? mode.size() : comma;
		if (!add_clause(mode.substr(start, end - start), actions)) {
			return std::nullopt;
		}
		start = end + 1;
	}
	return actions;
}

std::optional<std::vector<Action>> mode_of(const std::string_view mode)
{
	if (auto octal = octal_mode(mode)) {
		return octal;
	}
	return symbolic_mode(mode);
}

// Whether a file that is_executable is so after actions
bool is_executable_after(const std::vector<Action> &actions, bool is_executable)
{
	for (const Action &action : actions) {
		const bool x = action.has_x || (action.has_x_if_executable && is_executable);
		switch (action.operation) {
		case Operation::ADD: is_executable = is_executable || x; break;
		case Operation::REMOVE: is_executable = is_executable && !x; break;
		case Operation::SET: is_executable = x; break;
		}
	}
	return is_executable;
}

std::string why_not_changed(const std::string_view path, const fs::Entry &entry)
{
	if (auto reason = filetools::why_unchangeable(path)) {
		return *reason;
	}
	if ((entry.flags & fs::MODULE) != 0 && qos::runtime::clearance() > programs::CLEARANCE_MODULES) {
		return "a module: changing its flags requires clearance 1";
	}
	return "refused by fs (this place keeps no flags)";
}

bool change(const std::string_view given, const std::vector<Action> &actions)
{
	const auto path = qos::runtime::paths::fs_path(given);
	const auto entry = filetools::status_of(path);
	if (!entry) {
		filetools::report(PROGRAM, given, "no such file or directory");
		return false;
	}
	if (entry->type == fs::Type::DIRECTORY) {
		return true;
	}
	const bool is_executable = is_executable_after(actions, (entry->flags & fs::EXECUTABLE) != 0);
	const std::uint32_t flags = (entry->flags & fs::MODULE) | (is_executable ? fs::EXECUTABLE : 0);
	if (fs::set_flags(path, flags)) {
		return true;
	}
	filetools::report(PROGRAM, given, why_not_changed(path, *entry));
	return false;
}

} // namespace chmod::detail

int main()
{
	namespace detail = chmod::detail;
	auto arguments = qos::runtime::arguments();
	auto first = arguments.begin();
	if (first != arguments.end() && *first == "--") {
		++first;
	}
	if (arguments.end() - first < 2) {
		return detail::usage();
	}
	const auto actions = detail::mode_of(*first);
	if (!actions) {
		return detail::usage();
	}
	bool all_changed = true;
	for (auto file = first + 1; file != arguments.end(); ++file) {
		all_changed = detail::change(*file, *actions) && all_changed;
	}
	return all_changed ? detail::DONE : detail::FAILED;
}
