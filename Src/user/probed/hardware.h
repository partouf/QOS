// The Lua functions for the hardware, through the module probe: ports, MSRs,
// control registers, CPUID, physical memory, raw sectors, the screen, a
// restart (hardware.cpp)
#pragma once

#include <lua.hpp>

namespace probed::hardware {

int lua_port_read(lua_State *lua);
int lua_port_write(lua_State *lua);
int lua_rdmsr(lua_State *lua);
int lua_wrmsr(lua_State *lua);
int lua_cr(lua_State *lua);
int lua_cpuid(lua_State *lua);
int lua_peek(lua_State *lua);
int lua_poke(lua_State *lua);
int lua_disk_read(lua_State *lua);
int lua_disk_write(lua_State *lua);
int lua_disk_write_boot(lua_State *lua);
int lua_disk_flush(lua_State *lua);
int lua_show(lua_State *lua);
int lua_restart_after_reply(lua_State *lua);

} // namespace probed::hardware
