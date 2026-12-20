// The Lua state probed serves: the table qos and its prelude, print into
// output, running a chunk (lua_state.cpp)
#pragma once

#include <lua.hpp>

#include <cstdint>
#include <string>

namespace probed::lua_state {

extern std::string output;		// what the running chunk printed
extern bool restart_requested;	// qos.restart_after_reply

// Lua: print(...), into output instead of the terminal
int lua_print(lua_State *lua);
// An integer argument as a 32-bit word
std::uint32_t checked_word(lua_State *lua, int index);
lua_State *new_state();
// Runs chunk; false (with the error in output) if it failed
bool run_chunk(lua_State *lua, const std::string &chunk);

} // namespace probed::lua_state
