// sudo [-c CLEARANCE] [-k KEYFILE] COMMAND [ARGUMENTS...]: the program COMMAND
// with these arguments, as they are (no shell in between: a bare name is
// looked for in /sbin, /bin, then /data/bin, else give its path), run by sbin/sudod
// in CLEARANCE (2 to 9; without -g the most the key may grant), authorised by
// the private key in KEYFILE (OpenSSH's format, protected by a passphrase;
// default the user's own, /users/NAME.key, else /etc/sudo_key; both
// sbin/sudokey's). The passphrase is asked on the
// terminal without echo, or read as the first line of the standard input
// when that isn't a terminal; it never leaves this program: the key is
// unlocked here and signs sudod's challenge (Docs/Sudo.md). The command's
// output and errors come here, what comes in here goes to it, and its exit
// code is sudo's. Exits with 1 when refused or failed, 2 for wrong
// arguments.
#include "key_file.h"
#include "passphrase.h"
#include "../sudod/protocol.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <libssh/libssh.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace sudo::detail {

constexpr std::uint32_t TERMINAL_LOOK = 20;	// milliseconds between looks at the terminal for typed lines
constexpr std::uint32_t TERMINAL_TRIES = 3;	// passphrases typed before giving up
constexpr std::uint32_t PIECE = 4096;

struct Options {
	std::uint8_t clearance = protocol::ANY_CLEARANCE;
	std::string key = key_file::own_path();
	std::vector<std::string> command;	// the program and its arguments, as given
};

void usage()
{
	qos::runtime::println(qos::runtime::stream::err(), "usage: sudo [-c CLEARANCE] [-k KEYFILE] COMMAND [ARGUMENTS...]");
}

std::optional<Options> options_of(const qos::runtime::Arguments &arguments)
{
	Options options;
	std::uint32_t i = 0;
	for (; i < arguments.size() && arguments[i].starts_with('-'); ++i) {
		const std::string_view option = arguments[i];
		if (i + 1 >= arguments.size()) {
			return std::nullopt;
		}
		const std::string_view value = arguments[++i];
		if (option == "-c" || option == "-g") {	// -g: its name before
			std::uint32_t clearance{};
			const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), clearance);
			if (error != std::errc{} || end != value.data() + value.size() || clearance < 2 || clearance > 9) {
				return std::nullopt;
			}
			options.clearance = static_cast<std::uint8_t>(clearance);
		} else if (option == "-k") {
			options.key = value;
		} else {
			return std::nullopt;
		}
	}
	for (; i < arguments.size(); ++i) {
		options.command.emplace_back(arguments[i]);
	}
	if (options.command.empty()) {
		return std::nullopt;
	}
	return options;
}

// The key, unlocked with the passphrase asked for
ssh_key unlocked_key(const std::string &path, std::string &left_over)
{
	const auto text = key_file::read(path);
	if (!text) {
		qos::runtime::println(qos::runtime::stream::err(), "sudo: no key file {}", path);
		return nullptr;
	}
	const auto tries = passphrase::is_terminal() ? TERMINAL_TRIES : 1;
	for (std::uint32_t i = 0; i < tries; ++i) {
		auto given = passphrase::ask("sudo: passphrase for " + path + ": ", left_over);
		if (!given) {
			return nullptr;
		}
		const auto key = key_file::unlock(*text, *given);
		passphrase::forget(*given);
		if (key != nullptr) {
			return key;
		}
		qos::runtime::println(qos::runtime::stream::err(), "sudo: wrong passphrase (or {} is no private key)", path);
	}
	return nullptr;
}

// The connection to sudod: frames out and in
class Connection {
public:
	explicit Connection(const sockets::Stream stream) : stream_{stream} {}
	~Connection() { static_cast<void>(fs::close_socket(stream_)); }
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;

	void send(const protocol::Kind kind, const std::string_view payload) { outbox_ += protocol::frame(kind, payload); }
	bool has_output() const { return !outbox_.empty(); }

	// Sent what fits, received what came: false once sudod is gone
	bool move()
	{
		while (!outbox_.empty()) {
			const auto sent = fs::send(stream_, std::as_bytes(std::span{outbox_.data(), outbox_.size()}));
			if (sent == fs::NOT_YET) {
				break;
			}
			if (sent == 0 || sent == fs::FAILED) {
				return false;
			}
			outbox_.erase(0, sent);
		}
		char buffer[PIECE];
		for (;;) {
			const auto got = fs::receive(stream_, std::as_writable_bytes(std::span{buffer}));
			if (got == fs::NOT_YET) {
				return true;
			}
			if (got == 0 || got == fs::FAILED) {
				return false;
			}
			received_.append(buffer, got);
		}
	}

	std::optional<protocol::Frame> next()
	{
		bool is_too_big = false;
		return protocol::take_frame(received_, fs::SOCKET_BUFFER, is_too_big);
	}

	void wait(const std::uint32_t milliseconds)
	{
		sockets::WaitFor things[1]{{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream_),
			sockets::READABLE | (outbox_.empty() ? 0u : sockets::WRITABLE), 0}};
		static_cast<void>(fs::wait_sockets(things, milliseconds));
	}

	// The next frame, waiting for it; nullopt if sudod is gone first
	std::optional<protocol::Frame> wait_for_frame()
	{
		for (;;) {
			if (auto frame = next()) {
				return frame;
			}
			if (!move()) {
				return next();
			}
			if (auto frame = next()) {
				return frame;
			}
			wait(sockets::NO_TIME_LIMIT);
		}
	}

private:
	sockets::Stream stream_;
	std::string outbox_;
	std::string received_;
};

// The granted command's streams, until its exit code comes
std::uint32_t relay(Connection &connection, std::string &left_over)
{
	const bool is_terminal = passphrase::is_terminal();
	bool has_input = true;
	if (!left_over.empty()) {
		connection.send(protocol::Kind::INPUT, left_over);
		left_over.clear();
	}
	for (;;) {
		if (has_input && !connection.has_output()) {
			char buffer[PIECE];
			if (is_terminal) {
				const auto ready = channels::available(channels::IN);
				if (ready != 0 && ready != channels::NO_MODES) {
					const auto got = qos::runtime::stream::in().read({buffer, std::min<std::size_t>(ready, sizeof(buffer))});
					connection.send(protocol::Kind::INPUT, {buffer, got});
				}
			} else if (const auto got = qos::runtime::stream::in().read(buffer); got != 0) {
				connection.send(protocol::Kind::INPUT, {buffer, got});
			} else {
				connection.send(protocol::Kind::INPUT_END, {});
				has_input = false;
			}
		}
		const bool is_there = connection.move();
		while (auto frame = connection.next()) {
			switch (frame->kind) {
			case protocol::Kind::OUTPUT:
				qos::runtime::stream::out().write(std::string_view{frame->payload});
				qos::runtime::stream::out().flush();
				break;
			case protocol::Kind::ERRORS:
				qos::runtime::stream::err().write(std::string_view{frame->payload});
				break;
			case protocol::Kind::EXIT:
				return protocol::decode_number(frame->payload).value_or(1);
			default:
				break;
			}
		}
		if (!is_there) {
			qos::runtime::println(qos::runtime::stream::err(), "sudo: sudod ended the connection");
			return 1;
		}
		connection.wait(is_terminal || has_input ? TERMINAL_LOOK : sockets::NO_TIME_LIMIT);
	}
}

// Asked, proven, run: the exit code
std::uint32_t run(const Options &options)
{
	std::string left_over;
	const auto key = unlocked_key(options.key, left_over);
	if (key == nullptr) {
		return 1;
	}
	sockets::Stream stream{};
	if (fs::open_socket(protocol::SOCKET, stream) != 0) {
		ssh_key_free(key);
		qos::runtime::println(qos::runtime::stream::err(), "sudo: sbin/sudod doesn't run");
		return 1;
	}
	Connection connection{stream};
	const auto request = protocol::encode({options.clearance, qos::runtime::paths::working_directory(), options.command});
	connection.send(protocol::Kind::REQUEST, request);
	auto answer = connection.wait_for_frame();
	if (answer && answer->kind == protocol::Kind::CHALLENGE) {
		const auto text = protocol::signed_text(answer->payload, request);
		char *signature = nullptr;
		const bool is_signed = sshsig_sign(text.data(), text.size(), key, nullptr, protocol::NAMESPACE,
			SSHSIG_DIGEST_SHA2_512, &signature) == SSH_OK;
		ssh_key_free(key);
		if (!is_signed) {
			qos::runtime::println(qos::runtime::stream::err(), "sudo: can't sign with {}", options.key);
			return 1;
		}
		connection.send(protocol::Kind::SIGNATURE, signature);
		ssh_string_free_char(signature);
		answer = connection.wait_for_frame();
	} else {
		ssh_key_free(key);
	}
	if (answer && answer->kind == protocol::Kind::NOT_STARTED && answer->payload.size() >= 4) {
		// granted, but as sh would say: not found (127) or can't be run (126)
		qos::runtime::println(qos::runtime::stream::err(), "sudo: {}", std::string_view{answer->payload}.substr(4));
		return static_cast<int>(protocol::decode_number(std::string_view{answer->payload}.substr(0, 4)).value_or(1));
	}
	if (!answer || answer->kind != protocol::Kind::STARTED) {
		qos::runtime::println(qos::runtime::stream::err(), "sudo: refused: {}",
			answer && answer->kind == protocol::Kind::REFUSED ? std::string_view{answer->payload} : "sudod ended the connection"sv);
		return 1;
	}
	return relay(connection, left_over);
}

} // namespace sudo::detail

int main()
{
	const auto options = sudo::detail::options_of(qos::runtime::arguments());
	if (!options) {
		sudo::detail::usage();
		return 2;
	}
	ssh_init();
	return static_cast<int>(sudo::detail::run(*options));
}
