// The Lua functions for the hardware, through the module probe: ports, MSRs,
// control registers, CPUID, physical memory, raw sectors, the screen, a
// restart (see hardware.h)
#include "hardware.h"
#include "lua_state.h"

#include "qos/modules/modules.h"
#include "qos/modules/channels.h"
#include "qos/modules/probe.h"
#include "qos/runtime/module_call.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system_call.h"

#include <lua.hpp>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <charconv>
#include <cpuid.h>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace probed::hardware {

int lua_port_read(lua_State *lua)
{
	lua_pushinteger(lua, probe::port_read(lua_state::checked_word(lua, 1), lua_state::checked_word(lua, 2)));
	return 1;
}

int lua_port_write(lua_State *lua)
{
	probe::port_write(lua_state::checked_word(lua, 1), lua_state::checked_word(lua, 2), lua_state::checked_word(lua, 3));
	return 0;
}

// Lua: qos.rdmsr(index) -> the 64-bit value; qos.wrmsr(index, value)
int lua_rdmsr(lua_State *lua)
{
	char bytes[8] = {};
	if (!probe::msr_read(lua_state::checked_word(lua, 1), bytes)) {
		luaL_error(lua, "rdmsr: no value");	// only for a buffer that isn't 8 bytes
	}
	std::uint64_t value = 0;
	for (int i = 7; i >= 0; --i) {
		value = value << 8 | static_cast<std::uint8_t>(bytes[i]);
	}
	lua_pushinteger(lua, static_cast<lua_Integer>(value));
	return 1;
}

int lua_wrmsr(lua_State *lua)
{
	const auto value = static_cast<std::uint64_t>(luaL_checkinteger(lua, 2));
	probe::msr_write(lua_state::checked_word(lua, 1), static_cast<std::uint32_t>(value), static_cast<std::uint32_t>(value >> 32));
	return 0;
}

// Lua: qos.cr(number) -> CR0, CR2, CR3 or CR4
int lua_cr(lua_State *lua)
{
	lua_pushinteger(lua, probe::control(lua_state::checked_word(lua, 1)));
	return 1;
}

// Lua: qos.cpuid(leaf, subleaf) -> eax, ebx, ecx, edx
int lua_cpuid(lua_State *lua)
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	__cpuid_count(lua_state::checked_word(lua, 1), static_cast<unsigned int>(luaL_optinteger(lua, 2, 0)), eax, ebx, ecx, edx);
	lua_pushinteger(lua, eax);
	lua_pushinteger(lua, ebx);
	lua_pushinteger(lua, ecx);
	lua_pushinteger(lua, edx);
	return 4;
}

// Lua: qos.peek(physical, size) -> the bytes, or nil; qos.poke(physical, bytes) -> ok
int lua_peek(lua_State *lua)
{
	const auto address = static_cast<std::uint64_t>(luaL_checkinteger(lua, 1));
	std::string bytes(static_cast<std::size_t>(luaL_checkinteger(lua, 2)), '\0');
	if (!probe::memory_read(static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32), bytes)) {
		lua_pushnil(lua);
		return 1;
	}
	lua_pushlstring(lua, bytes.data(), bytes.size());
	return 1;
}

int lua_poke(lua_State *lua)
{
	const auto address = static_cast<std::uint64_t>(luaL_checkinteger(lua, 1));
	std::size_t length = 0;
	const char *data = luaL_checklstring(lua, 2, &length);
	lua_pushboolean(lua, probe::memory_write(static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32),
		std::span<const char>{data, length}));
	return 1;
}

// Lua: qos.disk_read(disk, lba, count) -> the bytes, or nil;
// qos.disk_write(disk, lba, bytes) -> ok; qos.disk_flush(disk) -> ok;
// qos.disk_write_boot(disk, bytes) -> ok (512 bytes, flushed: a
// stopgap for a partition table, tools/probe.py --data-partition)
int lua_disk_read(lua_State *lua)
{
	std::string bytes(static_cast<std::size_t>(luaL_checkinteger(lua, 3)) * 512, '\0');
	if (!probe::disk_read(lua_state::checked_word(lua, 1), lua_state::checked_word(lua, 2), bytes)) {
		lua_pushnil(lua);
		return 1;
	}
	lua_pushlstring(lua, bytes.data(), bytes.size());
	return 1;
}

int lua_disk_write(lua_State *lua)
{
	std::size_t length = 0;
	const char *data = luaL_checklstring(lua, 3, &length);
	lua_pushboolean(lua, probe::disk_write(lua_state::checked_word(lua, 1), lua_state::checked_word(lua, 2), std::span<const char>{data, length}));
	return 1;
}

int lua_disk_write_boot(lua_State *lua)
{
	std::size_t length = 0;
	const char *data = luaL_checklstring(lua, 2, &length);
	lua_pushboolean(lua, probe::disk_write_boot(lua_state::checked_word(lua, 1), std::span<const char>{data, length}));
	return 1;
}

int lua_disk_flush(lua_State *lua)
{
	lua_pushboolean(lua, probe::disk_flush(lua_state::checked_word(lua, 1)));
	return 1;
}

// Lua: qos.show(terminal) -> ok: the terminal (0-7) on the screen, as
// Alt+F1 .. Alt+F8 do (channels::show: clearances 0 to 2)
int lua_show(lua_State *lua)
{
	lua_pushboolean(lua, channels::show(static_cast<channels::Terminal>(lua_state::checked_word(lua, 1))));
	return 1;
}

// Lua: qos.restart_after_reply(): restart the machine once this answer is sent
int lua_restart_after_reply(lua_State *lua)
{
	lua_state::restart_requested = true;
	return 0;
}


} // namespace probed::hardware
