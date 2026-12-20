// The Lua functions for programs: qos.run, qos.status (programs.cpp)
#pragma once

#include <lua.hpp>

namespace probed::programs {

int lua_run(lua_State *lua);
int lua_status(lua_State *lua);
int lua_kill(lua_State *lua);

} // namespace probed::programs
