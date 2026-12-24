#pragma once

// The interface of the module userenv (Src/modules/userenv): environment
// groups, each with environment variables (key=value) and a working
// directory, shared by a program and the programs it starts. Plain C++: it
// needs nothing from QOS. Programs link against it by name (-luserenv);
// every program's runtime does (Src/user/runtime/crt0.cpp).
//
// A program joins a group once, at its start: the runtime calls
// join(parent) with the program that started it (qos::arguments::Block::
// parent), and gets that program's group, so a shell and the programs it
// runs share one; a program started by none (by a module, as at boot), or
// whose starter has no group, gets a group of its own. A group goes when
// the last program in it has ended. Only a program in a group may read or
// change it.
//
//   const auto group = qos::runtime::userenv_group();
//   userenv::set_var(group, "PATH"sv, "bin"sv);
//   userenv::set_cwd(group, "/etc"sv);
//
// Keys are case-insensitive (ASCII letters: "Path" finds "PATH"); a
// variable keeps the spelling it was first set with.

#include <cstdint>
#include <span>
#include <string_view>

namespace userenv {

// A group's number: 1, 2, ... in the order they were made, never reused
enum class Group : std::uint32_t {
	NONE = 0,
};

constexpr std::uint32_t FAILED = 0xFFFFFFFF;	// get_cwd, get_vars: the caller isn't in that group

// Limits: a key 1 to MAX_KEY bytes, without '=' or '\0'; a value at most
// MAX_VALUE bytes, without '\0'; a working directory 1 to MAX_CWD bytes,
// without '\0'; at most MAX_VARIABLES variables in a group
constexpr std::uint32_t MAX_KEY = 255;
constexpr std::uint32_t MAX_VALUE = 4095;
constexpr std::uint32_t MAX_CWD = 1023;
constexpr std::uint32_t MAX_VARIABLES = 256;

// userenv::join(parent) -> the group the calling program is in from now
// on: the one parent offers (below), else parent's, if parent is the
// program that started it and is in one; else a new group of its own. The
// group it is in already if it joined before; NONE if parent isn't its
// starter (nor NONE) or memory runs out.
Group join(std::uint32_t parent);

// For starting one program with variables of its own (posix_spawn): the
// caller offers a group, starts the program (RUN), and waits until that has
// taken it, which it does first thing (is_offered), before it offers
// another.
// userenv::offer(variables, cwd) -> whether the next program of the
// caller's that joins gets a new group instead of the caller's, with just
// these variables ("key=value\0" one after the other; of two with one key
// the last) and that working directory (empty: the caller's now). It takes
// the place of an earlier offer. False: a limit, or variables not of that
// form.
// userenv::is_offered() -> whether the caller's offer is still there.
// userenv::withdraw() takes it back: whether it was still there.
bool offer(std::span<const char> variables, std::string_view cwd);
bool is_offered();
bool withdraw();

// userenv::get_cwd(group, buffer) -> the length of the group's working
// directory, as much of it as fits copied into buffer (no '\0'); FAILED
// if the caller isn't in group
std::uint32_t get_cwd(Group group, std::span<char> buffer);

// userenv::set_cwd(group, cwd) -> whether the group's working directory is
// cwd now (false: the caller isn't in group, or cwd is empty, too long or
// has a '\0'). The path is kept as given: whether it exists is the
// caller's business.
bool set_cwd(Group group, std::string_view cwd);

// userenv::set_var(group, key, value) -> whether key=value is set in the
// group now: a new variable, or the new value of the one there (false: the
// caller isn't in group, a limit, or memory runs out)
bool set_var(Group group, std::string_view key, std::string_view value);

// userenv::unset_var(group, key) -> whether key is no longer set (true
// also if it wasn't; false: the caller isn't in group)
bool unset_var(Group group, std::string_view key);

// userenv::get_vars(group, buffer) -> the bytes all the group's variables
// take as "key=value\0" one after the other (ordered by key, ignoring case); as
// many whole ones as fit copied into buffer. FAILED if the caller isn't in
// group. A fresh copy: later changes don't reach it.
std::uint32_t get_vars(Group group, std::span<char> buffer);

// userenv::set_initial_var(key, value) -> whether groups made from now on
// (a program started by none, or whose starter has none) start with key
// set to value, as they start with PATH, HOME ("/"), SHELL, TERM,
// XDG_RUNTIME_DIR, WAYLAND_DISPLAY and NODE_OPTIONS ("--jitless"); the
// same limits as set_var. mods/startup sets HOME to /data/home when there
// is a data partition. Modules only.
bool set_initial_var(std::string_view key, std::string_view value);

} // namespace userenv
