// localsock: local sockets (fs::listen, open_socket, accept, send, receive,
// wait_sockets; qos/modules/fs.h) between two programs, without libposix.
// Started without arguments it is the server and starts itself as the
// client, with a word that says what that does:
//   echo     sends BYTES numbered bytes and checks that all come back
//   vanish   sends one byte and ends without closing
//   pass     passes a memory token, a stream and a listener of its own
// Prints each check; the exit code is the number that failed.
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/pages.h"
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
constexpr auto SIDE_NAME = "localsock side"sv;	// the "pass" client's own listener
constexpr std::uintptr_t SHARED_AT = 0x0C000000;	// the passed block, in either program
constexpr std::uint32_t SHARED_PAGES = 2;
constexpr std::uint32_t SHARED_WORDS = SHARED_PAGES * qos::runtime::PAGE_SIZE / sizeof(std::uint32_t);

std::uint32_t failed;

void check(const std::string_view what, const bool ok)
{
	failed += ok ? 0 : 1;
	qos::runtime::println("localsock: {} {}", what, ok ? "ok" : "FAILED");
	qos::runtime::stream::out().flush();
}

constexpr std::byte byte_at(const std::uint32_t at) { return static_cast<std::byte>(at * 7 + at / 251); }

constexpr std::uint32_t word_at(const std::uint32_t at) { return at * 3 + 1; }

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

// send until taken whole (it fits the ring); false if it can't be
bool send_all(const sockets::Stream stream, const std::span<const std::byte> data, const std::span<const fs::Passed> passed)
{
	for (std::uint32_t rounds = 0; rounds < 100; ++rounds) {
		const auto taken = fs::send(stream, data, passed);
		if (taken == data.size()) {
			return true;
		}
		if (taken != fs::NOT_YET) {
			return false;
		}
		sockets::WaitFor room[] = {waiting_on(stream, sockets::WRITABLE)};
		static_cast<void>(fs::wait_sockets(room, 2000));
	}
	return false;
}

// The client "pass": a block of its own (read-only for the server) and one
// end of a stream it made to itself on "AB", its listener on "C", a token
// on "D" (for a plain receive, which drops it), then "hello" over the
// passed stream; it keeps its block until the server closes
int pass_client()
{
	const auto token = qos::runtime::make_token();
	if (token == 0 || qos::runtime::map_shared_pages(SHARED_AT, SHARED_PAGES, token) != qos::runtime::SharedMapping::MAPPED) {
		return 30;
	}
	auto *const words = reinterpret_cast<std::uint32_t *>(SHARED_AT);
	for (std::uint32_t i = 0; i < SHARED_WORDS; ++i) {
		words[i] = word_at(i);
	}
	const auto reader = qos::runtime::derive_token(token, qos::syscall::Protection::READ_ONLY);
	sockets::Listener side_listener{};
	sockets::Stream side_client{};
	fs::Accepted side_server{};
	sockets::Stream stream{};
	if (reader == 0 || fs::listen(SIDE_NAME, side_listener) != 0 || fs::open_socket(SIDE_NAME, side_client) != 0
		|| fs::accept(side_listener, side_server) != 0 || fs::open_socket(NAME, stream) != 0) {
		return 31;
	}
	const std::byte ab[] = {std::byte{'A'}, std::byte{'B'}};
	const std::byte c[] = {std::byte{'C'}};
	const std::byte d[] = {std::byte{'D'}};
	const fs::Passed itself[] = {{fs::PassedKind::STREAM, static_cast<std::uint32_t>(stream), 0}};
	const fs::Passed not_held[] = {{fs::PassedKind::STREAM, static_cast<std::uint32_t>(side_server.stream) ^ 0x80000000u, 0}};
	if (fs::send(stream, ab, itself) != fs::NOT_PASSED || fs::send(stream, ab, not_held) != fs::NOT_PASSED) {
		return 32;
	}
	const fs::Passed first[] = {{fs::PassedKind::MEMORY, reader, SHARED_PAGES},
		{fs::PassedKind::STREAM, static_cast<std::uint32_t>(side_server.stream), 0}};
	const fs::Passed second[] = {{fs::PassedKind::LISTENER, static_cast<std::uint32_t>(side_listener), 0}};
	const fs::Passed third[] = {{fs::PassedKind::MEMORY, reader, SHARED_PAGES}};
	if (!send_all(stream, ab, first) || !send_all(stream, c, second) || !send_all(stream, d, third)) {
		return 33;
	}
	// on their way: they live without the client's own holds
	if (!fs::close_socket(side_server.stream) || !fs::close_listener(side_listener)) {
		return 34;
	}
	const std::byte hello[] = {std::byte{'h'}, std::byte{'i'}};
	if (!send_all(side_client, hello, {})) {
		return 35;
	}
	std::byte buffer[4];
	for (std::uint32_t rounds = 0; rounds < 100; ++rounds) {
		const auto count = fs::receive(stream, buffer);
		if (count == 0) {
			return 0;	// the server closed: done with the block
		}
		if (count != fs::NOT_YET) {
			return 36;
		}
		sockets::WaitFor end[] = {waiting_on(stream, sockets::READABLE)};
		static_cast<void>(fs::wait_sockets(end, 2000));
	}
	return 37;
}

// A receive with passed things, waited for; NO_SIZE if nothing came in 2 s
std::uint32_t receive_passed(const sockets::Stream stream, const std::span<std::byte> buffer, const std::span<fs::Passed> passed,
	std::uint32_t &count)
{
	for (std::uint32_t rounds = 0; rounds < 100; ++rounds) {
		const auto taken = fs::receive(stream, buffer, passed, count);
		if (taken != fs::NOT_YET) {
			return taken;
		}
		sockets::WaitFor some[] = {waiting_on(stream, sockets::READABLE)};
		static_cast<void>(fs::wait_sockets(some, 2000));
	}
	return fs::NO_SIZE;
}

// The server's side of "pass"
void take_passed(const sockets::Stream stream)
{
	std::byte buffer[16];
	fs::Passed passed[4]{};
	std::uint32_t count = 0;
	const auto taken = receive_passed(stream, buffer, passed, count);
	check("bytes with things passed: they stop at the next", taken == 2 && buffer[0] == std::byte{'A'} && buffer[1] == std::byte{'B'});
	check("a memory token and a stream came with them", count == 2 && passed[0].kind == fs::PassedKind::MEMORY
		&& passed[0].pages == SHARED_PAGES && passed[1].kind == fs::PassedKind::STREAM);
	check("the passed block mapped, its contents there", [&] {
		if (qos::runtime::map_shared_pages(SHARED_AT, passed[0].pages, passed[0].number) != qos::runtime::SharedMapping::MAPPED) {
			return false;
		}
		const auto *const words = reinterpret_cast<const std::uint32_t *>(SHARED_AT);
		for (std::uint32_t i = 0; i < SHARED_WORDS; ++i) {
			if (words[i] != word_at(i)) {
				return false;
			}
		}
		return qos::runtime::unmap_pages(SHARED_AT, SHARED_PAGES);
	}());
	const auto side = static_cast<sockets::Stream>(passed[1].number);
	std::uint32_t none = 0;
	const auto hello = receive_passed(side, buffer, {}, none);
	check("the passed stream works, its sender's own hold closed", hello == 2 && buffer[0] == std::byte{'h'} && none == 0);
	const auto c = receive_passed(stream, buffer, passed, count);
	check("a listener came with the next byte", c == 1 && buffer[0] == std::byte{'C'} && count == 1
		&& passed[0].kind == fs::PassedKind::LISTENER);
	fs::Accepted nobody{};
	const auto side_listener = static_cast<sockets::Listener>(passed[0].number);
	check("the passed listener is the receiver's", fs::accept(side_listener, nobody) == fs::NOT_YET);
	sockets::Listener again{};
	check("its name still taken", fs::listen(SIDE_NAME, again) == static_cast<std::uint32_t>(fs::SocketError::NAME_TAKEN) + 1);
	check("a plain receive drops what is passed", [&] {
		for (std::uint32_t rounds = 0; rounds < 100; ++rounds) {
			const auto taken = fs::receive(stream, buffer);
			if (taken != fs::NOT_YET) {
				return taken == 1 && buffer[0] == std::byte{'D'};
			}
			sockets::WaitFor some[] = {waiting_on(stream, sockets::READABLE)};
			static_cast<void>(fs::wait_sockets(some, 2000));
		}
		return false;
	}());
	check("close the passed listener and stream", fs::close_listener(side_listener) && fs::close_socket(side));
	check("the name is free once the passed listener is closed", [&] {
		return fs::listen(SIDE_NAME, again) == 0 && fs::close_listener(again);
	}());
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

	const auto passing = start("pass");
	if (accept_from(listener, passing, accepted)) {
		take_passed(accepted.stream);
		static_cast<void>(fs::close_socket(accepted.stream));
		check("the passing client", exit_code_of(passing) == 0);
	} else {
		check("accept the passing client", false);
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
	if (!arguments.empty() && arguments[0] == "pass") {
		return detail::pass_client();
	}
	return detail::server();
}
