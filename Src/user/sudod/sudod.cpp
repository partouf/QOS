// sudod: runs commands with a clearance of more privilege than their caller's, for
// whoever proves to hold a private key listed in etc/sudo_allow (sbin/sudo,
// Docs/Sudo.md). mods/startup runs it as a daemon (clearance 2), so it can grant
// clearances 2 to 9. It listens on the local socket "sudod"; for each caller it
// sends a random challenge, checks the caller's SSH signature of it and the
// request against the listed keys, then starts bin/sh -c COMMAND in the
// granted clearance and relays its streams and exit code. It also changes a
// user's password and key and what the key may grant, for that user or an
// administrator (user_requests.h). One line on its
// output for every grant and refusal. Exits with 2 if it can't listen.
#include "sessions.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <libssh/libssh.h>

#include <memory>
#include <vector>

namespace sudod::detail {

constexpr std::uint32_t BUSY_WAIT = 10;	// milliseconds, while a command runs: its streams can't be waited for

// The listener and every session's stream, what each waits for
std::vector<sockets::WaitFor> waits_for(const sockets::Listener listener,
	const std::vector<std::unique_ptr<sessions::Session>> &all)
{
	std::vector<sockets::WaitFor> things{{sockets::Kind::LISTENER, static_cast<std::uint32_t>(listener), sockets::READABLE, 0}};
	for (const auto &session : all) {
		things.push_back({sockets::Kind::STREAM, static_cast<std::uint32_t>(session->stream()),
			sockets::READABLE | (session->has_output() ? sockets::WRITABLE : 0u), 0});
	}
	return things;
}

} // namespace sudod::detail

int main()
{
	namespace detail = sudod::detail;
	ssh_init();
	sockets::Listener listener{};
	if (fs::listen(sudo::protocol::SOCKET, listener) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sudod: can't listen on the local socket {}", sudo::protocol::SOCKET);
		return 2;
	}
	std::vector<std::unique_ptr<sudod::sessions::Session>> sessions;
	for (;;) {
		bool is_busy = false;
		for (const auto &session : sessions) {
			is_busy = is_busy || session->is_busy();
		}
		auto things = detail::waits_for(listener, sessions);
		static_cast<void>(fs::wait_sockets(things, is_busy ? detail::BUSY_WAIT : sockets::NO_TIME_LIMIT));
		fs::Accepted accepted{};
		while (fs::accept(listener, accepted) == 0) {
			sessions.push_back(std::make_unique<sudod::sessions::Session>(accepted));
		}
		std::erase_if(sessions, [](const auto &session) { return !session->step(); });
	}
}
