// The Lua functions for programs: qos.run, qos.status (see programs.h)
#include "programs.h"
#include "lua_state.h"

#include "qos/modules/modules.h"
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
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

namespace probed::programs {

std::string_view field_text(lua_State *lua, const int index, const char *name)
{
	if (!lua_istable(lua, index)) {
		return {};
	}
	lua_getfield(lua, index, name);
	std::size_t length = 0;
	const char *text = lua_isstring(lua, -1) ? lua_tolstring(lua, -1, &length) : "";
	lua_pop(lua, 1);	// the string stays: the table holds it
	return {text, length};
}

// A file a program's output goes to, ready as a shell's > makes it: made
// if it isn't there, emptied unless appended to; false if neither works
bool prepare_output(const std::string_view path, const bool append)
{
	if (path.empty() || path == channels::NULL_DEVICE || path.starts_with(fs::STREAMS)) {
		return true;
	}
	fs::Entry entry;
	if (!fs::status(path, entry)) {
		return fs::create(path);
	}
	return append || fs::truncate(path, 0);
}

// Lua: qos.run(path [, {arguments...} [, {sharing = "allowed"|"own"|"only",
// in = FILE, out = FILE, err = FILE, append = BOOLEAN, clearance = N, terminal = N}]]) -> the program's
// number, or nil and why not (the system call RUN: it tries once). Where it
// runs: ALLOWED unless said; its streams: probed's (terminal 7) unless
// files are named (out and err made, or emptied unless append, as by sh's >).
int lua_run(lua_State *lua)
{
	const std::string_view path = luaL_checkstring(lua, 1);
	std::vector<std::string_view> arguments;
	if (lua_istable(lua, 2)) {
		const auto count = luaL_len(lua, 2);
		for (lua_Integer i = 1; i <= count; ++i) {
			lua_geti(lua, 2, i);
			std::size_t length = 0;
			const char *text = luaL_checklstring(lua, -1, &length);
			arguments.emplace_back(text, length);
			lua_pop(lua, 1);	// the string stays: the table holds it
		}
	}
	const auto sharing_name = field_text(lua, 3, "sharing");
	const auto sharing = sharing_name == "own" ? qos::run::Sharing::OWN_CORE
		: sharing_name == "only" ? qos::run::Sharing::ONLY : qos::run::Sharing::ALLOWED;
	bool append = false;
	if (lua_istable(lua, 3)) {
		lua_getfield(lua, 3, "append");
		append = lua_toboolean(lua, -1) != 0;
		lua_pop(lua, 1);
	}
	qos::runtime::Streams streams{.in = field_text(lua, 3, "in"), .out = field_text(lua, 3, "out"),
		.err = field_text(lua, 3, "err"), .append = append};
	std::uint32_t clearance = qos::run::CALLERS_CLEARANCE;	// clearance = N: one of less privilege
	if (lua_istable(lua, 3)) {
		if (lua_getfield(lua, 3, "clearance") == LUA_TNIL) {
			lua_pop(lua, 1);
			lua_getfield(lua, 3, "group");	// its name before
		}
		if (lua_isinteger(lua, -1)) {
			clearance = static_cast<std::uint32_t>(lua_tointeger(lua, -1));
		}
		lua_pop(lua, 1);
		lua_getfield(lua, 3, "terminal");	// terminal = N: the streams named by no file there
		if (lua_isinteger(lua, -1)) {
			streams.terminal = static_cast<std::uint32_t>(lua_tointeger(lua, -1));
		}
		lua_pop(lua, 1);
	}
	for (const auto output : {streams.out, streams.err}) {
		if (!prepare_output(output, append)) {
			lua_pushnil(lua);
			lua_pushfstring(lua, "%s can't be made or emptied", std::string{output}.c_str());
			return 2;
		}
	}
	const auto started = qos::runtime::run(path, arguments, sharing, streams, clearance);
	if (!started) {
		lua_pushnil(lua);
		const auto why = qos::runtime::describe(started.error());
		lua_pushlstring(lua, why.data(), why.size());
		return 2;
	}
	lua_pushinteger(lua, *started);
	return 1;
}

// Lua: qos.status(number) -> "running", "ended" and the exit code, or
// "no program" (the system call STATUS: at once)
int lua_status(lua_State *lua)
{
	const auto status = qos::runtime::status(lua_state::checked_word(lua, 1));
	switch (status.status) {
	case qos::run::Status::RUNNING:
		lua_pushliteral(lua, "running");
		return 1;
	case qos::run::Status::ENDED:
		lua_pushliteral(lua, "ended");
		lua_pushinteger(lua, status.exit_code);
		return 2;
	default:
		lua_pushliteral(lua, "no program");
		return 1;
	}
}

// Lua: qos.kill(number) -> "ending" (it and the programs started from it
// end at their next call into the kernel), or nil and "no program" / "not
// allowed" (the system call END: probed is a daemon, so it may end any
// program of its clearance or a less privileged one)
int lua_kill(lua_State *lua)
{
	switch (qos::runtime::end(lua_state::checked_word(lua, 1))) {
	case qos::run::EndResult::ENDING:
		lua_pushliteral(lua, "ending");
		return 1;
	case qos::run::EndResult::NO_PROGRAM:
		lua_pushnil(lua);
		lua_pushliteral(lua, "no program");
		return 2;
	case qos::run::EndResult::NOT_ALLOWED:
		break;
	}
	lua_pushnil(lua);
	lua_pushliteral(lua, "not allowed");
	return 2;
}

} // namespace probed::programs
