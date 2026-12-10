// probed [PORT]: investigating the machine over the network. A Lua state
// served on TCP port PORT (default 7070), one connection at a time, for
// good; the state stays between requests and connections. A request is a
// line "LUA BYTES" or "DATA BYTES" and that many bytes; the answer a line
// "OK BYTES" or "ERROR BYTES" and that many bytes:
//
//   LUA: the bytes are a Lua chunk, run; the answer is what it printed and
//        its results (or the error with a traceback)
//   DATA: the bytes become the string qos.data (an image to write, ...)
//
// The table qos reaches everything: every module export (qos.call, by
// name or Id, with the module listings qos.modules and qos.exports), the
// system calls (qos.syscall), starting programs and asking how they are
// (qos.run, qos.status), and through the module probe the hardware:
// I/O ports, MSRs, control registers, physical memory, raw sectors, and a
// restart once the answer is out (qos.restart_after_reply). tools/probe.py
// is the client. Exits with 1 for bad arguments, 2 if it can't listen.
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

namespace probed::detail {

constexpr std::uint32_t DEFAULT_PORT = 7070;
constexpr std::uint32_t HEADER_MAX = 64;
constexpr std::uint32_t REQUEST_MAX = 64u << 20;	// 64MB
constexpr std::uint32_t EXPORT_WORDS = 8;		// module_api::MAX_WORDS
constexpr timespec RESTART_DELAY{0, 500000000};	// for the answer to leave

std::string output;		// what the running chunk printed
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

// The Id of an export given by Id or by its mangled name
std::uint32_t export_id(lua_State *lua, const int index)
{
	if (lua_type(lua, index) == LUA_TNUMBER) {
		return checked_word(lua, index);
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
	lua_pushinteger(lua, qos::runtime::system_call(checked_word(lua, 1), word(2), word(3), word(4)));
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

// Lua: qos.exports(module) -> {{id, name, flags, highest_group}, ...}
int lua_exports(lua_State *lua)
{
	modules::Module module{};
	if (!modules::module(checked_word(lua, 1), module)) {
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
		lua_pushinteger(lua, symbol.highest_group);
		lua_setfield(lua, -2, "highest_group");
		const auto name = symbol.name_view();
		lua_pushlstring(lua, name.data(), name.size());
		lua_setfield(lua, -2, "name");
		lua_rawseti(lua, -2, static_cast<lua_Integer>(i + 1));
	}
	return 1;
}

// Lua: qos.port_read(port, width), qos.port_write(port, width, value)
int lua_port_read(lua_State *lua)
{
	lua_pushinteger(lua, probe::port_read(checked_word(lua, 1), checked_word(lua, 2)));
	return 1;
}

int lua_port_write(lua_State *lua)
{
	probe::port_write(checked_word(lua, 1), checked_word(lua, 2), checked_word(lua, 3));
	return 0;
}

// Lua: qos.rdmsr(index) -> the 64-bit value; qos.wrmsr(index, value)
int lua_rdmsr(lua_State *lua)
{
	char bytes[8] = {};
	if (!probe::msr_read(checked_word(lua, 1), bytes)) {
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
	probe::msr_write(checked_word(lua, 1), static_cast<std::uint32_t>(value), static_cast<std::uint32_t>(value >> 32));
	return 0;
}

// Lua: qos.cr(number) -> CR0, CR2, CR3 or CR4
int lua_cr(lua_State *lua)
{
	lua_pushinteger(lua, probe::control(checked_word(lua, 1)));
	return 1;
}

// Lua: qos.cpuid(leaf, subleaf) -> eax, ebx, ecx, edx
int lua_cpuid(lua_State *lua)
{
	unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
	__cpuid_count(checked_word(lua, 1), static_cast<unsigned int>(luaL_optinteger(lua, 2, 0)), eax, ebx, ecx, edx);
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
	if (!probe::disk_read(checked_word(lua, 1), checked_word(lua, 2), bytes)) {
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
	lua_pushboolean(lua, probe::disk_write(checked_word(lua, 1), checked_word(lua, 2), std::span<const char>{data, length}));
	return 1;
}

int lua_disk_write_boot(lua_State *lua)
{
	std::size_t length = 0;
	const char *data = luaL_checklstring(lua, 2, &length);
	lua_pushboolean(lua, probe::disk_write_boot(checked_word(lua, 1), std::span<const char>{data, length}));
	return 1;
}

int lua_disk_flush(lua_State *lua)
{
	lua_pushboolean(lua, probe::disk_flush(checked_word(lua, 1)));
	return 1;
}

// Lua: qos.show(terminal) -> ok: the terminal (0-7) on the screen, as
// Alt+F1 .. Alt+F8 do (channels::show: groups 0 to 2)
int lua_show(lua_State *lua)
{
	lua_pushboolean(lua, channels::show(static_cast<channels::Terminal>(checked_word(lua, 1))));
	return 1;
}

// Lua: qos.restart_after_reply(): restart the machine once this answer is sent
int lua_restart_after_reply(lua_State *lua)
{
	restart_requested = true;
	return 0;
}

// The text of an optional string field of the table at index ("" if absent)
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

// Lua: qos.run(path [, {arguments...} [, {sharing = "allowed"|"own"|"only",
// in = FILE, out = FILE, err = FILE, append = BOOLEAN, group = N, terminal = N}]]) -> the program's
// number, or nil and why not (the system call RUN: it tries once). Where it
// runs: ALLOWED unless said; its streams: probed's (terminal 7) unless
// files are named.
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
	std::uint32_t group = qos::run::CALLERS_GROUP;	// group = N: one of less privilege
	if (lua_istable(lua, 3)) {
		lua_getfield(lua, 3, "group");
		if (lua_isinteger(lua, -1)) {
			group = static_cast<std::uint32_t>(lua_tointeger(lua, -1));
		}
		lua_pop(lua, 1);
		lua_getfield(lua, 3, "terminal");	// terminal = N: the streams named by no file there
		if (lua_isinteger(lua, -1)) {
			streams.terminal = static_cast<std::uint32_t>(lua_tointeger(lua, -1));
		}
		lua_pop(lua, 1);
	}
	const auto started = qos::runtime::run(path, arguments, sharing, streams, group);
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
	const auto status = qos::runtime::status(checked_word(lua, 1));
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

constexpr luaL_Reg QOS_FUNCTIONS[] = {
	{"call", lua_call_export},
	{"out", lua_out},
	{"text", lua_text},
	{"buffer", lua_buffer},
	{"syscall", lua_syscall},
	{"run", lua_run},
	{"show", lua_show},
	{"status", lua_status},
	{"modules", lua_modules},
	{"exports", lua_exports},
	{"port_read", lua_port_read},
	{"port_write", lua_port_write},
	{"rdmsr", lua_rdmsr},
	{"wrmsr", lua_wrmsr},
	{"cr", lua_cr},
	{"cpuid", lua_cpuid},
	{"peek", lua_peek},
	{"poke", lua_poke},
	{"disk_read", lua_disk_read},
	{"disk_write", lua_disk_write},
	{"disk_write_boot", lua_disk_write_boot},
	{"disk_flush", lua_disk_flush},
	{"restart_after_reply", lua_restart_after_reply},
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

bool send_all(const int connection, const std::string_view bytes)
{
	std::size_t sent = 0;
	while (sent < bytes.size()) {
		const auto count = send(connection, bytes.data() + sent, bytes.size() - sent, 0);
		if (count <= 0) {
			return false;
		}
		sent += static_cast<std::size_t>(count);
	}
	return true;
}

bool receive_all(const int connection, std::string &bytes, const std::size_t size)
{
	bytes.resize(size);
	std::size_t received = 0;
	while (received < size) {
		const auto count = recv(connection, bytes.data() + received, size - received, 0);
		if (count <= 0) {
			return false;
		}
		received += static_cast<std::size_t>(count);
	}
	return true;
}

// The request line, without '\n'; false if the connection ended
bool receive_header(const int connection, std::string &header)
{
	header.clear();
	char c = 0;
	while (header.size() < HEADER_MAX) {
		if (recv(connection, &c, 1, 0) != 1) {
			return false;
		}
		if (c == '\n') {
			return true;
		}
		header += c;
	}
	return false;
}

bool answer(const int connection, const bool ok, const std::string_view body)
{
	const auto header = std::string{ok ? "OK " : "ERROR "} + std::to_string(body.size()) + "\n";
	return send_all(connection, header) && send_all(connection, body);
}

// Serves one connection until it ends
void serve(lua_State *lua, const int connection)
{
	std::string header;
	std::string body;
	while (receive_header(connection, header)) {
		const auto space = header.find(' ');
		const std::string_view kind = std::string_view{header}.substr(0, space);
		std::uint32_t size = 0;
		const auto size_text = space == std::string::npos ? std::string_view{} : std::string_view{header}.substr(space + 1);
		const auto [end, error] = std::from_chars(size_text.data(), size_text.data() + size_text.size(), size);
		if (error != std::errc{} || size > REQUEST_MAX || (kind != "LUA" && kind != "DATA")) {
			answer(connection, false, "a request is \"LUA BYTES\" or \"DATA BYTES\", then the bytes\n");
			return;
		}
		if (!receive_all(connection, body, size)) {
			return;
		}
		bool ok = true;
		if (kind == "DATA") {
			lua_getglobal(lua, "qos");
			lua_pushlstring(lua, body.data(), body.size());
			lua_setfield(lua, -2, "data");
			lua_pop(lua, 1);
			output = std::to_string(body.size()) + " bytes in qos.data\n";
		} else {
			ok = run_chunk(lua, body);
		}
		body = {};
		if (!answer(connection, ok, output) || restart_requested) {
			return;
		}
	}
}

} // namespace probed::detail

int main()
{
	namespace detail = probed::detail;
	const auto arguments = qos::runtime::arguments();
	std::uint32_t port = detail::DEFAULT_PORT;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(),
		arguments[0].data() + arguments[0].size(), port).ec != std::errc{})) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: probed [PORT]");
		return 1;
	}
	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<std::uint16_t>(port));
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	if (listener < 0 || bind(listener, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0
		|| listen(listener, 1) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "probed: can't listen on TCP port {}", port);
		return 2;
	}
	lua_State *lua = detail::new_state();
	qos::runtime::println("probed: Lua on TCP port {}", port);
	qos::runtime::stream::out().flush();
	for (;;) {
		const int connection = accept(listener, nullptr, nullptr);
		if (connection < 0) {
			continue;
		}
		detail::serve(lua, connection);
		close(connection);
		if (detail::restart_requested) {
			nanosleep(&detail::RESTART_DELAY, nullptr);
			probe::restart();
		}
	}
}
