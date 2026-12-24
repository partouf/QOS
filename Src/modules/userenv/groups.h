// The environment groups and which program is in which (see
// qos/modules/userenv.h). Groups and programs are plain numbers here; 0 is
// none. Programs on several processors call at once: one lock over the
// groups and the memberships, held only while one of these runs.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace userenv::groups {

constexpr std::uint32_t NONE = 0;
constexpr std::uint32_t FAILED = 0xFFFFFFFF;

// Subscribe to the ends of programs; false if that can't be done
bool init();

// Take the programs that ended out of their groups, and the groups left
// empty away; each call below does this first
void forget_ended();

// program into the group parent offers, else the one parent (NONE: none) is in, else
// into a new group; the group, or NONE if memory runs out. The group
// program is in already if it is in one.
std::uint32_t join(std::uint32_t program, std::uint32_t parent);

// What the next program joining with this parent gets (userenv::offer);
// false if variables or cwd aren't valid
bool offer(std::uint32_t parent, std::span<const char> variables, std::string_view cwd);
bool is_offered(std::uint32_t parent);
bool withdraw(std::uint32_t parent);

// Whether program is in group
bool is_member(std::uint32_t program, std::uint32_t group);

// The group's working directory into buffer (as much as fits); its
// length, FAILED if there is no such group
std::uint32_t copy_cwd(std::uint32_t group, std::span<char> buffer);
bool set_cwd(std::uint32_t group, std::string_view cwd);

bool set_variable(std::uint32_t group, std::string_view key, std::string_view value);
// What groups made from now on start with (userenv::set_initial_var)
bool set_initial_variable(std::string_view key, std::string_view value);
bool unset_variable(std::uint32_t group, std::string_view key);

// "key=value\0" for each variable into buffer (the whole ones that fit);
// the bytes they all take, FAILED if there is no such group
std::uint32_t copy_variables(std::uint32_t group, std::span<char> buffer);

} // namespace userenv::groups
