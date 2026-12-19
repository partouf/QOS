// localsock: local sockets (fs::listen, open_socket, accept, send, receive,
// wait_sockets; qos/modules/fs.h) between two programs, without libposix.
// Started without arguments it is the server and starts itself as the
// client, with a word that says what that does:
//   echo     sends BYTES numbered bytes and checks that all come back
//   vanish   sends one byte and ends without closing
// Prints each check; the exit code is the number that failed.
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace localsock::detail {

using namespace std::literals;

constexpr auto NAME = "localsock test"sv;
constexpr std::uint32_t BYTES = 1000000;	// many times round each ring
constexpr std::uint32_t PIECE = 7000;	// not a divisor of the ring

std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("localsock: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

constexpr std::byte byte_at(const std::uint32_t at) { return static_cast<std::byte>(at * 7 + at / 251); }

// Milliseconds since QKernel started
std::uint64_t now_ms()
{
	const auto now = qos::runtime::clock::monotonic();
	return now ? static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(*now).count()) : 0;
}

std::uint32_t start(const std::string_view what)
{
	const std::string_view arguments[] = {what};
	const auto program = qos::runtime::run("data/test/localsock", arguments, qos::run::Sharing::ALLOWED, {});
	return program ? *program : 0;
}

std::uint32_t exit_code_of(const std::uint32_t program)
{
	constexpr std::uint32_t MOST_RESTS = 8000;	// 4 s
	for (std::uint32_t rests = 0; program != 0 && rests < MOST_RESTS; ++rests) {
		const auto state = qos::runtime::status(program);
		if (state.status != qos::run::Status::RUNNING) {
			return state.exit_code;
		}
		qos::runtime::rest(500);
	}
	return 0xFFFFFFFF;
}

sockets::WaitFor waiting_on(const sockets::Stream stream, const std::uint32_t events)
{
	return {sockets::Kind::STREAM, static_cast<std::uint32_t>(stream), events, 0};
}

// The client "echo": everything sent while what comes back is read (both
// rings are small: neither side may only send); 0 if all came back right
int echo_client()
{
	sockets::Stream stream{};
	if (fs::open_socket(NAME, stream) != 0) {
		return 10;
	}
	std::vector<std::byte> out(PIECE);
	std::vector<std::byte> in(PIECE);
	std::uint32_t sent = 0;
	std::uint32_t received = 0;
	while (received < BYTES) {
		if (sent < BYTES) {
			const auto count = std::min(PIECE, BYTES - sent);
			for (std::uint32_t i = 0; i < count; ++i) {
				out[i] = byte_at(sent + i);
			}
			const auto taken = fs::send(stream, std::span{out}.first(count));
			if (taken == fs::NO_SIZE) {
				return 11;
			}
			sent += taken == fs::NOT_YET ? 0 : taken;
		}
		const auto count = fs::receive(stream, in);
		if (count == fs::NO_SIZE || count == 0) {
			return 12;
		}
		if (count != fs::NOT_YET) {
			for (std::uint32_t i = 0; i < count; ++i) {
				if (in[i] != byte_at(received + i)) {
					return 13;
				}
			}
			received += count;
			continue;
		}
		sockets::WaitFor things[] = {waiting_on(stream, sockets::READABLE | (sent < BYTES ? sockets::WRITABLE : 0))};
		if (fs::wait_sockets(things, 2000) == 0) {
			return 14;	// nothing for 2 s
		}
	}
	return fs::close_socket(stream) ? 0 : 15;
}

int vanish_client()
{
	sockets::Stream stream{};
	if (fs::open_socket(NAME, stream) != 0) {
		return 20;
	}
	const std::byte one[] = {std::byte{42}};
	return fs::send(stream, one) == 1 ? 0 : 21;	// and no close: its end closes it
}

// The server's side of "echo": what comes, back; whether all went and then the end came
bool echo(const sockets::Stream stream)
{
	std::vector<std::byte> buffer(3 * PIECE);
	std::uint32_t total = 0;
	for (;;) {
		const auto count = fs::receive(stream, buffer);
		if (count == 0) {
			return total == BYTES;
		}
		if (count == fs::NO_SIZE) {
			return false;
		}
		if (count == fs::NOT_YET) {
			sockets::WaitFor things[] = {waiting_on(stream, sockets::READABLE)};
			if (fs::wait_sockets(things, 2000) == 0) {
				return false;
			}
			continue;
		}
		for (std::uint32_t at = 0; at < count;) {
			const auto taken = fs::send(stream, std::span{buffer}.subspan(at, count - at));
			if (taken == fs::NO_SIZE) {
				return false;
			}
			if (taken == fs::NOT_YET) {
				sockets::WaitFor things[] = {waiting_on(stream, sockets::WRITABLE)};
				if (fs::wait_sockets(things, 2000) == 0) {
					return false;
				}
				continue;
			}
			at += taken;
		}
		total += count;
	}
}

// One stream from the client started with what: accepted after waiting on
// the listener, and the program at its other end the one started
bool accept_from(const sockets::Listener listener, const std::uint32_t client, fs::Accepted &accepted)
{
	sockets::WaitFor things[] = {{sockets::Kind::LISTENER, static_cast<std::uint32_t>(listener), sockets::READABLE, 0}};
	return client != 0 && fs::wait_sockets(things, 2000) == 1 && things[0].ready == sockets::READABLE
		&& fs::accept(listener, accepted) == 0 && accepted.program == client;
}

int server()
{
	sockets::Listener listener{};
	check("listen", fs::listen(NAME, listener) == 0);
	sockets::Listener again{};
	check("the name taken", fs::listen(NAME, again) == static_cast<std::uint32_t>(fs::SocketError::NAME_TAKEN) + 1);
	check("an empty name", fs::listen("", again) == static_cast<std::uint32_t>(fs::SocketError::BAD_NAME) + 1);
	sockets::Stream stream{};
	check("nobody listens", fs::open_socket("nobody listens here", stream)
		== static_cast<std::uint32_t>(fs::SocketError::NO_LISTENER) + 1);
	fs::Accepted accepted{};
	check("nothing to accept", fs::accept(listener, accepted) == fs::NOT_YET);
	sockets::WaitFor things[] = {{sockets::Kind::LISTENER, static_cast<std::uint32_t>(listener), sockets::READABLE, 0}};
	const auto before = now_ms();
	const auto none = fs::wait_sockets(things, 50);
	const auto waited = now_ms() - before;
	check("a wait runs out", none == 0 && waited >= 50 && waited < 500);

	const auto client = start("echo");
	if (accept_from(listener, client, accepted)) {
		const auto echo_start = now_ms();
		check("echo, then the end", echo(accepted.stream));
		const auto took = now_ms() - echo_start;
		qos::runtime::println("localsock: {} bytes there and back in {} ms", BYTES, took);
		check("the client got all back", exit_code_of(client) == 0);
		const std::byte one[] = {std::byte{1}};
		check("sending after the other side closed", fs::send(accepted.stream, one) == fs::NO_SIZE);
		check("close", fs::close_socket(accepted.stream));
		check("closed for good", fs::send(accepted.stream, one) == fs::NO_SIZE && !fs::close_socket(accepted.stream));
	} else {
		check("accept the echo client", false);
	}

	const auto vanishing = start("vanish");
	if (accept_from(listener, vanishing, accepted)) {
		check("the vanished client's byte, then the end", [&] {
			std::byte buffer[4];
			for (std::uint32_t rounds = 0; rounds < 100; ++rounds) {
				const auto count = fs::receive(accepted.stream, buffer);
				if (count == 0) {
					return false;	// the end before the byte
				}
				if (count == 1 && buffer[0] == std::byte{42}) {
					sockets::WaitFor end[] = {waiting_on(accepted.stream, sockets::READABLE)};
					return fs::wait_sockets(end, 2000) == 1 && fs::receive(accepted.stream, buffer) == 0;
				}
				sockets::WaitFor some[] = {waiting_on(accepted.stream, sockets::READABLE)};
				static_cast<void>(fs::wait_sockets(some, 2000));
			}
			return false;
		}());
		check("its exit code", exit_code_of(vanishing) == 0);
		static_cast<void>(fs::close_socket(accepted.stream));
	} else {
		check("accept the vanishing client", false);
	}

	check("close the listener", fs::close_listener(listener));
	check("the name is free again", fs::open_socket(NAME, stream) == static_cast<std::uint32_t>(fs::SocketError::NO_LISTENER) + 1);
	check("a closed listener", fs::accept(listener, accepted) == static_cast<std::uint32_t>(fs::SocketError::NOT_YOURS) + 1);
	qos::runtime::println("localsock: {} checks failed", failed);
	return static_cast<int>(failed);
}

} // namespace localsock::detail

int main()
{
	namespace detail = localsock::detail;
	const auto arguments = qos::runtime::arguments();
	if (!arguments.empty() && arguments[0] == "echo") {
		return detail::echo_client();
	}
	if (!arguments.empty() && arguments[0] == "vanish") {
		return detail::vanish_client();
	}
	return detail::server();
}
