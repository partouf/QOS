// login [--again] [NAME]: asks a name (unless given) and a password on the
// terminal it is on, and has sbin/sudod check them and start the user's shell
// there, with the user's uid, groups and clearance; it needs no privilege
// itself. Exits with the shell's exit code once that ended; --again: asks
// for the next name instead, for a terminal that has only this. Exits with
// 1 when it can't (no terminal, no sudod, three times refused), 2 for wrong
// arguments.
#include "../sudo/passphrase.h"
#include "../sudod/client.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace login::detail {

constexpr std::uint32_t TRIES = 3;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

struct Options {
	bool again = false;
	std::string name;
};

std::optional<Options> options_of(const qos::runtime::Arguments &arguments)
{
	Options options;
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		const std::string_view word = arguments[i];
		if (word == "--again") {
			options.again = true;
		} else if (word.starts_with('-') || !options.name.empty()) {
			return std::nullopt;
		} else {
			options.name = word;
		}
	}
	return options;
}

// A line typed, as it is shown; nothing at the end of the input (Ctrl+D)
std::optional<std::string> typed_name()
{
	qos::runtime::stream::err().write(std::string_view{"QOS login: "});
	char buffer[256];
	std::string line;
	do {
		const auto got = qos::runtime::stream::in().read(buffer);
		if (got == 0) {
			return std::nullopt;
		}
		line.append(buffer, got);
	} while (!line.ends_with('\n'));
	line.pop_back();
	return line;
}

// Logged in until the shell ended: its exit code; nothing if refused
std::optional<int> log_in(const std::string &name, std::string &password)
{
	using Kind = sudo::protocol::Kind;
	sudod::client::Connection connection;
	if (!connection.is_open()) {
		sudo::passphrase::forget(password);
		qos::runtime::println(qos::runtime::stream::err(), "login: sbin/sudod doesn't run");
		return std::nullopt;
	}
	auto request = sudo::protocol::encode_words({name, password});
	sudo::passphrase::forget(password);
	connection.send(Kind::LOGIN, request);
	sudo::passphrase::forget(request);
	const auto answer = connection.receive();
	if (!answer || answer->kind != Kind::STARTED) {
		qos::runtime::println(qos::runtime::stream::err(), "login: {}", sudod::client::why_refused(answer));
		return std::nullopt;
	}
	const auto end = connection.receive();
	return end && end->kind == Kind::EXIT ? static_cast<int>(sudo::protocol::decode_number(end->payload).value_or(FAILED)) : FAILED;
}

int run(const Options &options)
{
	std::uint32_t refused = 0;
	for (;;) {
		const auto name = options.name.empty() ? typed_name() : std::optional{options.name};
		if (!name && !options.again) {
			return FAILED;
		}
		if (!name || name->empty()) {
			continue;
		}
		std::string left_over;
		auto password = sudo::passphrase::ask("password: ", left_over);
		if (!password && !options.again) {
			return FAILED;
		}
		if (!password) {
			continue;
		}
		const auto code = log_in(*name, *password);
		if (options.again) {
			continue;
		}
		if (code) {
			return *code;
		}
		if (++refused == TRIES) {
			return FAILED;
		}
	}
}

} // namespace login::detail

int main()
{
	const auto options = login::detail::options_of(qos::runtime::arguments());
	if (!options) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: login [--again] [NAME]");
		return login::detail::WRONG_ARGUMENTS;
	}
	if (!sudo::passphrase::is_terminal()) {
		qos::runtime::println(qos::runtime::stream::err(), "login: not on a terminal");
		return login::detail::FAILED;
	}
	return login::detail::run(*options);
}
