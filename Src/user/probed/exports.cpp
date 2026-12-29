// The Lua functions for module exports and system calls: qos.call, qos.out,
// qos.text, qos.buffer, qos.syscall, qos.modules, qos.exports (see exports.h)
#include "exports.h"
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

namespace probed::exports {

// module_api::MAX_WORDS
constexpr std::uint32_t EXPORT_WORDS = 8;

// The Id of an export given by Id or by its mangled name
std::uint32_t export_id(lua_State *lua, const int index)
{
	if (lua_type(lua, index) == LUA_TNUMBER) {
		return lua_state::checked_word(lua, index);
	}
	std::size_t length = 0;
	const char *name = luaL_checklstring(lua, index, &length);
	const auto id = qos::runtime::lookup_export(std::string_view{name, length});
	if (id == qos::syscall::ERROR) {
		luaL_error(lua, "no export %s (or not open to programs)", name);
	}
	return id;
}

// Whether plain Lua strings go to the export as a std::string_view (size,
// then pointer) rather than as a buffer (pointer, then size): its mangled
// name has a string_view and no span
bool takes_text(const std::uint32_t id)
{
	modules::Symbol symbol{};
	if (!modules::symbol(id, std::span<char>{reinterpret_cast<char *>(&symbol), sizeof(symbol)})) {
		return false;
	}
	const auto name = symbol.name_view();
	return name.find("basic_string_view") != std::string_view::npos && name.find("span") == std::string_view::npos;
}

// Lua: qos.call(export, ...) -> its result, then each qos.out buffer's
// bytes. export: a mangled name or an Id. Arguments: an integer is one
// word, a string a buffer (pointer, size) or, for exports that take
// std::string_view, a text (size, pointer); qos.text(s) and qos.buffer(s)
// say which; qos.out(n) is n bytes the export writes.
int lua_call_export(lua_State *lua)
{
	const auto id = export_id(lua, 1);
	const bool text_by_default = takes_text(id);
	std::uint32_t words[EXPORT_WORDS] = {};
	std::uint32_t used = 0;
	std::vector<std::string> outs;
	outs.reserve(EXPORT_WORDS);
	const auto add = [&](const std::uint32_t word) {
		if (used == EXPORT_WORDS) {
			luaL_error(lua, "more than %d argument words", static_cast<int>(EXPORT_WORDS));
		}
		words[used++] = word;
	};
	const auto add_bytes = [&](const char *data, const std::size_t size, const bool as_text) {
		const auto pointer = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(data));
		if (as_text) {
			add(static_cast<std::uint32_t>(size));
			add(pointer);
		} else {
			add(pointer);
			add(static_cast<std::uint32_t>(size));
		}
	};
	const int count = lua_gettop(lua);
	for (int i = 2; i <= count; ++i) {
		if (lua_isinteger(lua, i)) {
			add(static_cast<std::uint32_t>(lua_tointeger(lua, i)));
		} else if (lua_type(lua, i) == LUA_TSTRING) {
			std::size_t length = 0;
			const char *data = lua_tolstring(lua, i, &length);
			add_bytes(data, length, text_by_default);
		} else if (lua_istable(lua, i)) {
			lua_getfield(lua, i, "kind");
			const std::string_view kind = lua_isstring(lua, -1) ? lua_tostring(lua, -1) : "";
			lua_getfield(lua, i, "value");
			if (kind == "out") {
				outs.emplace_back(static_cast<std::size_t>(luaL_checkinteger(lua, -1)), '\0');
				add_bytes(outs.back().data(), outs.back().size(), false);
			} else if (kind == "text" || kind == "buffer") {
				std::size_t length = 0;
				const char *data = luaL_checklstring(lua, -1, &length);
				add_bytes(data, length, kind == "text");	// the string stays referenced by argument i
			} else {
				luaL_error(lua, "argument %d: a table that isn't qos.out, qos.text or qos.buffer", i - 1);
			}
			lua_pop(lua, 2);
		} else {
			luaL_error(lua, "argument %d: an integer, a string, qos.out, qos.text or qos.buffer", i - 1);
		}
	}
	using Export = std::uint32_t(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
		std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
	const auto result = qos::runtime::call<Export>(id, words[0], words[1], words[2], words[3], words[4], words[5],
		words[6], words[7]);
	lua_pushinteger(lua, result);
	for (const auto &out : outs) {
		lua_pushlstring(lua, out.data(), out.size());
	}
	return 1 + static_cast<int>(outs.size());
}

// Lua: qos.out(n), qos.text(s), qos.buffer(s): marked arguments of qos.call
int marked(lua_State *lua, const char *kind)
{
	lua_createtable(lua, 0, 2);
	lua_pushstring(lua, kind);
	lua_setfield(lua, -2, "kind");
	lua_pushvalue(lua, 1);
	lua_setfield(lua, -2, "value");
	return 1;
}

int lua_out(lua_State *lua)
{
	luaL_checkinteger(lua, 1);
	return marked(lua, "out");
}

int lua_text(lua_State *lua)
{
	luaL_checkstring(lua, 1);
	return marked(lua, "text");
}

int lua_buffer(lua_State *lua)
{
	luaL_checkstring(lua, 1);
	return marked(lua, "buffer");
}

// Lua: qos.syscall(number, a, b, c) -> EAX
int lua_syscall(lua_State *lua)
{
	const auto word = [&](const int index) {
		return static_cast<std::uint32_t>(luaL_optinteger(lua, index, 0));
	};
	lua_pushinteger(lua, qos::runtime::system_call(lua_state::checked_word(lua, 1), word(2), word(3), word(4)));
	return 1;
}

// Lua: qos.modules() -> {{index, name, base, size, first, count, flags}, ...}
int lua_modules(lua_State *lua)
{
	lua_newtable(lua);
	modules::Module module{};
	for (std::uint32_t index = 0; modules::module(index, module); ++index) {
		lua_createtable(lua, 0, 7);
		const auto set = [&](const char *field, const std::uint32_t value) {
			lua_pushinteger(lua, value);
			lua_setfield(lua, -2, field);
		};
		set("index", module.index);
		set("base", module.base);
		set("size", module.size);
		set("first", module.first_export);
		set("count", module.export_count);
		set("flags", module.registry_flags);
		const auto name = module.name_view();
		lua_pushlstring(lua, name.data(), name.size());
		lua_setfield(lua, -2, "name");
		lua_rawseti(lua, -2, index + 1);
	}
	return 1;
}

// Lua: qos.exports(module) -> {{id, name, flags, highest_clearance}, ...}
int lua_exports(lua_State *lua)
{
	modules::Module module{};
	if (!modules::module(lua_state::checked_word(lua, 1), module)) {
		return luaL_error(lua, "no module %d", static_cast<int>(lua_tointeger(lua, 1)));
	}
	lua_newtable(lua);
	for (std::uint32_t i = 0; i < module.export_count; ++i) {
		modules::Symbol symbol{};
		if (!modules::symbol(module.first_export + i,
			std::span<char>{reinterpret_cast<char *>(&symbol), sizeof(symbol)})) {
			continue;
		}
		lua_createtable(lua, 0, 4);
		lua_pushinteger(lua, symbol.id);
		lua_setfield(lua, -2, "id");
		lua_pushinteger(lua, symbol.flags);
		lua_setfield(lua, -2, "flags");
		lua_pushinteger(lua, symbol.highest_clearance);
		lua_setfield(lua, -2, "highest_clearance");
		const auto name = symbol.name_view();
		lua_pushlstring(lua, name.data(), name.size());
		lua_setfield(lua, -2, "name");
		lua_rawseti(lua, -2, static_cast<lua_Integer>(i + 1));
	}
	return 1;
}


} // namespace probed::exports
