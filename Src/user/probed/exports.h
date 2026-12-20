// The Lua functions for module exports and system calls: qos.call, qos.out,
// qos.text, qos.buffer, qos.syscall, qos.modules, qos.exports (exports.cpp)
#pragma once

#include <lua.hpp>

namespace probed::exports {

int lua_call_export(lua_State *lua);
int lua_out(lua_State *lua);
int lua_text(lua_State *lua);
int lua_buffer(lua_State *lua);
int lua_syscall(lua_State *lua);
int lua_modules(lua_State *lua);
int lua_exports(lua_State *lua);

} // namespace probed::exports
