// The Lua state probed serves (see lua_state.h)
#include "lua_state.h"
#include "exports.h"
#include "hardware.h"
#include "programs.h"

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

namespace probed::lua_state {

std::string output;
bool restart_requested = false;

// Lua: print(...), into output instead of the terminal
int lua_print(lua_State *lua)
{
	const int count = lua_gettop(lua);
	for (int i = 1; i <= count; ++i) {
		std::size_t length = 0;
		const char *text = luaL_tolstring(lua, i, &length);
		if (i > 1) {
			output += '\t';
		}
		output.append(text, length);
		lua_pop(lua, 1);
	}
	output += '\n';
	return 0;
}

std::uint32_t checked_word(lua_State *lua, const int index)
{
	return static_cast<std::uint32_t>(luaL_checkinteger(lua, index));
}

constexpr luaL_Reg QOS_FUNCTIONS[] = {
	{"call", exports::lua_call_export},
	{"out", exports::lua_out},
	{"text", exports::lua_text},
	{"buffer", exports::lua_buffer},
	{"syscall", exports::lua_syscall},
	{"run", programs::lua_run},
	{"show", hardware::lua_show},
	{"status", programs::lua_status},
	{"kill", programs::lua_kill},
	{"modules", exports::lua_modules},
	{"exports", exports::lua_exports},
	{"port_read", hardware::lua_port_read},
	{"port_write", hardware::lua_port_write},
	{"rdmsr", hardware::lua_rdmsr},
	{"wrmsr", hardware::lua_wrmsr},
	{"cr", hardware::lua_cr},
	{"cpuid", hardware::lua_cpuid},
	{"peek", hardware::lua_peek},
	{"poke", hardware::lua_poke},
	{"disk_read", hardware::lua_disk_read},
	{"disk_write", hardware::lua_disk_write},
	{"disk_write_boot", hardware::lua_disk_write_boot},
	{"disk_flush", hardware::lua_disk_flush},
	{"restart_after_reply", hardware::lua_restart_after_reply},
	{nullptr, nullptr},
};

// Shorter names, written in Lua on top of the above
constexpr std::string_view PRELUDE = R"lua(
function qos.inb(port) return qos.port_read(port, 1) end
function qos.inw(port) return qos.port_read(port, 2) end
function qos.inl(port) return qos.port_read(port, 4) end
function qos.outb(port, value) qos.port_write(port, 1, value) end
function qos.outw(port, value) qos.port_write(port, 2, value) end
function qos.outl(port, value) qos.port_write(port, 4, value) end
-- PCI configuration space through ports 0xCF8/0xCFC
function qos.pci_read(bus, slot, func, offset)
	qos.outl(0xCF8, 0x80000000 | bus << 16 | slot << 11 | func << 8 | (offset & 0xFC))
	return qos.inl(0xCFC)
end
function qos.pci_write(bus, slot, func, offset, value)
	qos.outl(0xCF8, 0x80000000 | bus << 16 | slot << 11 | func << 8 | (offset & 0xFC))
	qos.outl(0xCFC, value)
end
-- bytes as hex, 16 per line, with offsets from base
function qos.hex(bytes, base)
	base = base or 0
	local lines = {}
	for at = 1, #bytes, 16 do
		local piece = bytes:sub(at, at + 15)
		lines[#lines + 1] = string.format("%08x  %-48s %s", base + at - 1,
			piece:gsub(".", function(c) return string.format("%02x ", c:byte()) end),
			(piece:gsub("[^\32-\126]", ".")))
	end
	return table.concat(lines, "\n")
end
-- the exports whose name contains text: id, name
function qos.find(text)
	local found = {}
	for _, module in ipairs(qos.modules()) do
		for _, export in ipairs(qos.exports(module.index)) do
			if export.name:find(text, 1, true) then
				found[#found + 1] = string.format("%4d %s%s", export.id, export.name,
					export.flags & 1 ~= 0 and " (modules only)" or "")
			end
		end
	end
	return table.concat(found, "\n")
end
)lua";

lua_State *new_state()
{
	lua_State *lua = luaL_newstate();
	luaL_openlibs(lua);
	lua_register(lua, "print", lua_print);
	luaL_newlib(lua, QOS_FUNCTIONS);
	lua_setglobal(lua, "qos");
	if (luaL_dostring(lua, std::string{PRELUDE}.c_str()) != LUA_OK) {
		qos::runtime::println(qos::runtime::stream::err(), "probed: prelude: {}", lua_tostring(lua, -1));
		lua_pop(lua, 1);
	}
	return lua;
}

int traceback(lua_State *lua)
{
	luaL_traceback(lua, lua, luaL_tolstring(lua, 1, nullptr), 1);
	return 1;
}

// Runs chunk; false (with the error in output) if it failed
bool run_chunk(lua_State *lua, const std::string &chunk)
{
	output.clear();
	lua_pushcfunction(lua, traceback);
	const int handler = lua_gettop(lua);
	if (luaL_loadbuffer(lua, chunk.data(), chunk.size(), "=request") != LUA_OK
		|| lua_pcall(lua, 0, LUA_MULTRET, handler) != LUA_OK) {
		output += lua_tostring(lua, -1);
		output += '\n';
		lua_settop(lua, handler - 1);
		return false;
	}
	const int results = lua_gettop(lua) - handler;
	for (int i = 1; i <= results; ++i) {
		std::size_t length = 0;
		const char *text = luaL_tolstring(lua, handler + i, &length);
		output.append(text, length);
		output += i < results ? '\t' : '\n';
		lua_pop(lua, 1);
	}
	lua_settop(lua, handler - 1);
	return true;
}

} // namespace probed::lua_state
