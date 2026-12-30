#pragma once

// The interface of the module userenv (Src/modules/userenv): environment
// groups, each with environment variables (key=value) and a working
// directory, shared by a program and the programs it starts; and the users
// and groups of the system (below). Plain C++: it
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
// XDG_RUNTIME_DIR and WAYLAND_DISPLAY; the same limits as set_var. mods/startup sets HOME to homes()
// if its volume is there. Modules only.
bool set_initial_var(std::string_view key, std::string_view value);

// Users and groups. A user has a uid, a name and a default group, and may be
// in more groups; these are groups as on Linux (etc/passwd, etc/group, in
// Linux's format). A group's line in etc/clearances ("GID CLEARANCE  # ...")
// links it to a clearance (programs::CLEARANCE_...), which its users' programs
// get at login (4 to 9). Nothing here gives a running program anything.
//
// A file gives no more than whoever may write it has: with a line in a file
// that requires clearance 4, no clearance below 4 can be had (the limits
// below). Every call reads the files, so what an editor changed counts at once.

constexpr std::uint32_t NO_ID = 0xFFFFFFFF;		// no uid or gid; where one is made: a new one
constexpr std::uint32_t NO_CLEARANCE = 0xFFFFFFFF;	// a group without a line in etc/clearances

struct User {
	std::uint32_t uid;
	std::uint32_t gid;	// its default group
	std::uint32_t limit;	// what etc/passwd requires: no lower clearance through this user
};
static_assert(sizeof(User) == 12);

struct UserGroup {
	std::uint32_t gid;
	std::uint32_t clearance;	// the one it is linked to, already no lower than etc/clearances requires; or NO_CLEARANCE
	std::uint32_t limit;		// what etc/group requires: no lower clearance through its members
	std::uint32_t members;		// how many it lists (not those whose default group it is)
};
static_assert(sizeof(UserGroup) == 16);

// userenv::user_at(index, out) -> the user on that place (from 0) of
// etc/passwd; false past the last. userenv::find_user(uid, out),
// find_user(name, out): of two alike the first. Call the overloads below.
[[nodiscard]] bool user_at(std::uint32_t index, std::span<char> out);
[[nodiscard]] bool find_user(std::uint32_t uid, std::span<char> out);
[[nodiscard]] bool find_user(std::string_view name, std::span<char> out);
// The same for groups
[[nodiscard]] bool group_at(std::uint32_t index, std::span<char> out);
[[nodiscard]] bool find_group(std::uint32_t gid, std::span<char> out);
[[nodiscard]] bool find_group(std::string_view name, std::span<char> out);

[[nodiscard]] inline bool user_at(const std::uint32_t index, User &user)
{
	return userenv::user_at(index, std::span<char>{reinterpret_cast<char *>(&user), sizeof(user)});
}
[[nodiscard]] inline bool find_user(const std::uint32_t uid, User &user)
{
	return userenv::find_user(uid, std::span<char>{reinterpret_cast<char *>(&user), sizeof(user)});
}
[[nodiscard]] inline bool find_user(const std::string_view name, User &user)
{
	return userenv::find_user(name, std::span<char>{reinterpret_cast<char *>(&user), sizeof(user)});
}
[[nodiscard]] inline bool group_at(const std::uint32_t index, UserGroup &group)
{
	return userenv::group_at(index, std::span<char>{reinterpret_cast<char *>(&group), sizeof(group)});
}
[[nodiscard]] inline bool find_group(const std::uint32_t gid, UserGroup &group)
{
	return userenv::find_group(gid, std::span<char>{reinterpret_cast<char *>(&group), sizeof(group)});
}
[[nodiscard]] inline bool find_group(const std::string_view name, UserGroup &group)
{
	return userenv::find_group(name, std::span<char>{reinterpret_cast<char *>(&group), sizeof(group)});
}

enum class UserText : std::uint32_t {
	NAME = 0,
	FULL_NAME = 1,
	HOME = 2,
	SHELL = 3,
	PASSWORD = 4,	// a hash of it ("$argon2id$...", bin/passwd); "x": none, nothing fits it
};

// These give a text's length, as much of it as fits copied into buffer (no
// '\0'); FAILED if there is no such user, group or member.
// userenv::group_member(gid, index, buffer): the name of a user etc/group
// lists for it, from index 0
std::uint32_t user_text(std::uint32_t uid, UserText which, std::span<char> buffer);
std::uint32_t group_name(std::uint32_t gid, std::span<char> buffer);
std::uint32_t group_member(std::uint32_t gid, std::uint32_t index, std::span<char> buffer);

// userenv::group_of_user(uid, index) -> the gid of one of the user's groups:
// index 0 its default one, whose clearance it gets at login, then those that
// list it (gid 0 only for uid 0, whatever etc/group says); NO_ID past the last
std::uint32_t group_of_user(std::uint32_t uid, std::uint32_t index);

// userenv::login_clearance(uid) -> the clearance the user gets at login: what
// its default group is linked to (its other groups don't count),
// UNLINKED_CLEARANCE if that isn't, and never a lower one than LOGIN_LIMIT or
// than etc/passwd, etc/group and etc/clearances require: more rights come only
// from sudo. NO_CLEARANCE: no such user, or one nobody logs in as: uid 0 (what
// the system's own programs run as) and whose default group is gid 0.
constexpr std::uint32_t UNLINKED_CLEARANCE = 5;
constexpr std::uint32_t LOGIN_LIMIT = 4;
std::uint32_t login_clearance(std::uint32_t uid);

// userenv::homes(buffer) -> the length of the directory new users' homes are
// in, as much of it as fits copied into buffer: etc/homes.conf's, /data/home
// without that file. Homes that users have are in etc/passwd.
std::uint32_t homes(std::span<char> buffer);

enum class AccountChange : std::uint32_t {
	DONE = 0,
	NO_SUCH_USER = 1,
	NO_SUCH_GROUP = 2,
	EXISTS = 3,		// the name or the number is another's
	INVALID = 4,		// a name with other characters than letters, digits, "_-." (a letter or "_" first), a ':' or control character, a path without its '/', a group's clearance below LOGIN_LIMIT or above 9
	NOT_ALLOWED = 5,	// one of the files requires a lower clearance than the caller has, or than the one asked for
	IN_USE = 6,		// a user's default group, or the user with uid 0
	NO_ID_LEFT = 7,
	BUSY = 8,		// another change is being made: try again
	NOT_WRITTEN = 9,	// a file couldn't be read or written (the disk, or etc/ is full)
	ONLY_ROOT = 10,		// the group with gid 0: nobody but the user with uid 0 is ever in it
};

// The changes: for programs of clearance 3 or lower (sudo), NOT_ALLOWED for
// others. Each is on the disk when it returns DONE; each file is replaced
// whole, and requires clearance 3 or lower from then on. Cut short between
// two files, at most a group without its user, or an unused line, is left.
//
// userenv::add_user(name, uid, gid): with home NAME in homes() (not made
// here) and shell /bin/sh. uid NO_ID: a new one, from 1000. gid NO_ID: a
// group of its own, with the user's name (and number, if that is free).
// userenv::set_homes(place): etc/homes.conf, a path from the root without a
// '/' at its end (else INVALID); for users made from now on.
// userenv::remove_user(uid): also out of the groups that list it, and its
// own group (with its name) if nobody else is in that. Its files stay.
// userenv::add_group(name, gid): gid NO_ID: a new one, from 1000.
// userenv::remove_group(gid): with its clearance.
// userenv::link_group(gid, clearance): NO_CLEARANCE: not linked.
[[nodiscard]] AccountChange set_homes(std::string_view place);
[[nodiscard]] AccountChange add_user(std::string_view name, std::uint32_t uid, std::uint32_t gid);
[[nodiscard]] AccountChange remove_user(std::uint32_t uid);
[[nodiscard]] AccountChange set_user_text(std::uint32_t uid, UserText which, std::string_view text);
[[nodiscard]] AccountChange set_user_group(std::uint32_t uid, std::uint32_t gid);
[[nodiscard]] AccountChange add_group(std::string_view name, std::uint32_t gid);
[[nodiscard]] AccountChange remove_group(std::uint32_t gid);
[[nodiscard]] AccountChange rename_group(std::uint32_t gid, std::string_view name);
[[nodiscard]] AccountChange add_member(std::uint32_t gid, std::uint32_t uid);
[[nodiscard]] AccountChange remove_member(std::uint32_t gid, std::uint32_t uid);
[[nodiscard]] AccountChange link_group(std::uint32_t gid, std::uint32_t clearance);

} // namespace userenv
