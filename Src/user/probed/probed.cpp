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

namespace probed::detail {

constexpr std::uint32_t DEFAULT_PORT = 7070;
constexpr std::uint32_t HEADER_MAX = 64;
constexpr std::uint32_t REQUEST_MAX = 64u << 20;	// 64MB
constexpr timespec RESTART_DELAY{0, 500000000};	// for the answer to leave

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
			lua_state::output = std::to_string(body.size()) + " bytes in qos.data\n";
		} else {
			ok = lua_state::run_chunk(lua, body);
		}
		body = {};
		if (!answer(connection, ok, lua_state::output) || lua_state::restart_requested) {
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
	lua_State *lua = probed::lua_state::new_state();
	qos::runtime::println("probed: Lua on TCP port {}", port);
	qos::runtime::stream::out().flush();
	for (;;) {
		const int connection = accept(listener, nullptr, nullptr);
		if (connection < 0) {
			continue;
		}
		detail::serve(lua, connection);
		close(connection);
		if (probed::lua_state::restart_requested) {
			nanosleep(&detail::RESTART_DELAY, nullptr);
			probe::restart();
		}
	}
}
