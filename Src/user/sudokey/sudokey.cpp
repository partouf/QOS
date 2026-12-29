// sudokey [-c CLEARANCE] [-t TERMINAL] [-k KEYFILE]: with a key in KEYFILE
// already, its passphrase changed (below); without one, the key sudo signs
// with made (Docs/Sudo.md): a new Ed25519 key pair and a random passphrase
// (three groups of four characters); the private key, encrypted with it, in
// KEYFILE (default /etc/sudo_key) of clearance CLEARANCE, and the public key added
// to /etc/sudo_allow as one that may grant CLEARANCE (default 3). Only for
// daemons (clearances 0-2: sudo_allow must be of clearance 2 or lower); the install
// CD runs it before the installer. The passphrase is shown only on terminal
// TERMINAL (default 1), which is brought on the screen; never on terminal 0,
// whose lines also go to COM1 and the boot log.
// Changing the passphrase (as ssh-keygen -p does):
// the old one, then the new one twice; the key itself stays, and so does
// sudo_allow. Who may not rewrite KEYFILE has it rewritten through sudo,
// unlocked with the old passphrase, with the file's clearance.
// sudokey --store KEYFILE: the standard input, a private key in OpenSSH's
// format, written to KEYFILE (what the two above run with KEYFILE's clearance).
// Exits with 0 when done, 1 when refused or failed, 2 for wrong arguments.
#include "openssh_key.h"
#include "../sudo/key_file.h"
#include "../sudo/passphrase.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/randomness.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <libssh/libssh.h>

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace sudokey::detail {

constexpr std::string_view ALLOWED_KEYS = "etc/sudo_allow";
constexpr std::string_view SUDO = "sbin/sudo";
constexpr std::uint32_t DEFAULT_CLEARANCE = programs::CLEARANCE_PRIVILEGED_USERS;
constexpr std::uint32_t DEFAULT_TERMINAL = 1;
// 32 characters, none that looks like another (no I, O, 0, 1): 5 bits each
constexpr std::string_view ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
constexpr std::uint32_t PASSPHRASE_GROUPS = 3;
constexpr std::uint32_t GROUP_LENGTH = 4;
constexpr std::size_t SHORTEST_PASSPHRASE = 10;	// one chosen later
constexpr std::uint32_t REST = 10000;	// microseconds between looks at a program started

static_assert(ALPHABET.size() == 32);

enum class Mode {
	MAKE,
	STORE,
};

struct Options {
	Mode mode = Mode::MAKE;
	std::uint32_t clearance = DEFAULT_CLEARANCE;
	std::uint32_t terminal = DEFAULT_TERMINAL;
	std::string key = std::string{sudo::key_file::DEFAULT_PATH};
};

std::optional<std::uint32_t> number_of(const std::string_view text, const std::uint32_t lowest, const std::uint32_t highest)
{
	std::uint32_t value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value < lowest || value > highest) {
		return std::nullopt;
	}
	return value;
}

std::optional<Options> options_of(const qos::runtime::Arguments &arguments)
{
	Options options;
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		const auto option = arguments[i];
		if (i + 1 >= arguments.size()) {
			return std::nullopt;
		}
		const auto value = arguments[++i];
		if (option == "--store") {
			options.mode = Mode::STORE;
			options.key = value;
		} else if (option == "-k") {
			options.key = value;
		} else if (option == "-c" || option == "-g") {	// -g: its name before
			const auto clearance = number_of(value, programs::CLEARANCE_DAEMONS, programs::CLEARANCE_LOWEST);
			if (!clearance) {
				return std::nullopt;
			}
			options.clearance = *clearance;
		} else if (option == "-t") {
			const auto terminal = number_of(value, 1, channels::TERMINALS - 1);
			if (!terminal) {
				return std::nullopt;
			}
			options.terminal = *terminal;
		} else {
			return std::nullopt;
		}
	}
	return options;
}

void say_error(const std::string_view text)
{
	qos::runtime::println(qos::runtime::stream::err(), "sudokey: {}", text);
}

// Writes text into the file at path (fs's form), making it if it isn't there
bool write_file(const std::string &path, const std::string_view text)
{
	if (fs::exists(path) ? !fs::truncate(path, 0) : !fs::create(path)) {
		return false;
	}
	std::uint64_t at = 0;
	while (at < text.size()) {
		const auto written = fs::write(path, at, text.substr(at));
		if (written == fs::FAILED || written == 0) {
			return false;
		}
		at += written;
	}
	return true;
}

// path started with arguments, input on its standard input (a stream of fs,
// so it doesn't pass through a file); the other streams the terminal (or
// this program's). Its exit code, once it ended; nullopt if it didn't start.
std::optional<std::uint32_t> run_with_input(const std::string_view path, const std::span<const std::string_view> arguments,
	const std::string_view input, const std::uint32_t terminal, const std::uint32_t clearance)
{
	static std::uint32_t made = 0;
	const auto stream = std::string{fs::STREAMS} + "/sudokey-" + std::to_string(qos::runtime::program_number()) + '-'
		+ std::to_string(++made);
	if (!fs::create(stream)) {
		say_error("no room for a stream");
		return std::nullopt;
	}
	for (std::uint32_t at = 0; at < input.size();) {
		const auto written = fs::write(stream, 0, input.substr(at, fs::STREAM_PIECE));
		if (written == fs::FAILED || written == fs::NOT_YET || written == 0) {
			fs::remove(stream);
			say_error("the stream took less than was to go into it");
			return std::nullopt;
		}
		at += written;
	}
	const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ALLOWED, {.in = stream, .terminal = terminal}, clearance);
	fs::remove(stream);	// what is in it is read, then its end
	if (!started) {
		say_error("/" + std::string{path} + ": " + std::string{qos::runtime::describe(started.error())});
		return std::nullopt;
	}
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(REST);
		now = qos::runtime::status(*started);
	}
	return now.status == qos::run::Status::ENDED ? std::optional{now.exit_code} : std::nullopt;
}

std::optional<std::string> random_passphrase()
{
	std::array<char, PASSPHRASE_GROUPS * GROUP_LENGTH> random{};
	if (!randomness::fill(random)) {
		return std::nullopt;
	}
	std::string passphrase;
	for (std::uint32_t i = 0; i < random.size(); ++i) {
		if (i != 0 && i % GROUP_LENGTH == 0) {
			passphrase += '-';
		}
		passphrase += ALPHABET[static_cast<unsigned char>(random[i]) % ALPHABET.size()];	// 256 is a multiple of 32: even
		random[i] = '\0';
	}
	return passphrase;
}

// The public key as a line of etc/sudo_allow
std::optional<std::string> allowance_line(const ssh_key key, const std::uint32_t clearance)
{
	char *base64 = nullptr;
	if (ssh_pki_export_pubkey_base64(key, &base64) != SSH_OK) {
		return std::nullopt;
	}
	auto line = std::to_string(clearance) + ' ' + ssh_key_type_to_char(ssh_key_type(key)) + ' ' + base64 + " sudokey\n";
	ssh_string_free_char(base64);
	return line;
}

bool add_allowance(const std::string_view line)
{
	const std::string path{ALLOWED_KEYS};
	fs::Entry entry{};
	if (!fs::status(path, entry)) {
		return write_file(path, line);
	}
	const auto size = fs::size(path);
	return size != fs::NO_SIZE && fs::write(path, size, line) == line.size();
}

// The passphrase on a terminal of its own, which is shown: nowhere else
bool show(const std::string &passphrase, const std::uint32_t terminal)
{
	auto text = "\nsudo passphrase: " + passphrase + "\n(write it down: it is shown only now; sudokey changes it."
		" Alt+F1: terminal 0)\n";
	const auto code = run_with_input("bin/cat"sv, {}, text, terminal, qos::run::CALLERS_CLEARANCE);
	sudo::passphrase::forget(text);
	return code == 0u && channels::show(static_cast<channels::Terminal>(terminal));
}

std::uint32_t change(const Options &options);

std::uint32_t make(const Options &options)
{
	// a key there already: its passphrase is changed; a new key only where
	// there is none
	const auto key_path = qos::runtime::paths::fs_path(options.key);
	if (fs::exists(key_path)) {
		return change(options);
	}
	if (qos::runtime::clearance() > programs::CLEARANCE_DAEMONS) {
		say_error("making the key requires clearance 2: it is added to /etc/sudo_allow");
		return 1;
	}
	fs::Entry entry{};
	if (fs::status(ALLOWED_KEYS, entry) && entry.clearance > programs::CLEARANCE_DAEMONS) {
		say_error("/" + std::string{ALLOWED_KEYS} + " requires clearance " + std::to_string(entry.clearance) + ": sudod wouldn't use it");
		return 1;
	}
	ssh_key key = nullptr;
	if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) != SSH_OK) {
		say_error("can't make a key");
		return 1;
	}
	auto passphrase = random_passphrase();
	const auto text = passphrase ? openssh_key::encrypted(key, *passphrase, openssh_key::ROUNDS) : std::nullopt;
	const auto line = allowance_line(key, options.clearance);
	ssh_key_free(key);
	if (!text || !line) {
		say_error("can't make a key");
		return 1;
	}
	const std::array<std::string_view, 2> store{"--store"sv, "/" + key_path};
	if (run_with_input(qos::runtime::program_name(), store, *text, qos::run::CALLERS_STREAMS, options.clearance) != 0u) {
		say_error("can't write /" + key_path);
		return 1;
	}
	if (!add_allowance(*line)) {
		say_error("can't add the key to /" + std::string{ALLOWED_KEYS});
		return 1;
	}
	const bool is_shown = show(*passphrase, options.terminal);
	sudo::passphrase::forget(*passphrase);
	if (!is_shown) {
		say_error("can't show the passphrase");
		return 1;
	}
	qos::runtime::println("sudokey: sudo key made (/{}, granting clearance {}); its passphrase is on terminal {} (Alt+F{})",
		key_path, options.clearance, options.terminal, options.terminal + 1);
	return 0;
}

// The new passphrase, typed twice
std::optional<std::string> new_passphrase(std::string &left_over)
{
	auto first = sudo::passphrase::ask("sudokey: new passphrase: ", left_over);
	if (!first) {
		return std::nullopt;
	}
	auto second = sudo::passphrase::ask("sudokey: the new passphrase again: ", left_over);
	const bool is_same = second && *second == *first;
	if (second) {
		sudo::passphrase::forget(*second);
	}
	if (!is_same || first->size() < SHORTEST_PASSPHRASE) {
		say_error(is_same ? "a passphrase of at least " + std::to_string(SHORTEST_PASSPHRASE) + " characters, please"
				  : "the two weren't the same"s);
		sudo::passphrase::forget(*first);
		return std::nullopt;
	}
	return first;
}

std::uint32_t change(const Options &options)
{
	const auto key_path = qos::runtime::paths::fs_path(options.key);
	const auto text = sudo::key_file::read(options.key);
	fs::Entry entry{};
	if (!text || !fs::status(key_path, entry)) {
		say_error("no key file /" + key_path);
		return 1;
	}
	auto &err = qos::runtime::stream::err();	// where the questions are asked
	qos::runtime::println(err, "sudokey: changing the passphrase of /{}. You'll type:", key_path);
	qos::runtime::println(err, "  1. the current passphrase;");
	qos::runtime::println(err, "  2. a new passphrase, twice: at least {} characters, any you can type (spaces too).", SHORTEST_PASSPHRASE);
	qos::runtime::println(err, "Nothing is shown while you type; Backspace corrects, Ctrl+C gives up.");
	std::string left_over;
	auto old_passphrase = sudo::passphrase::ask("sudokey: current passphrase: ", left_over);
	if (!old_passphrase) {
		return 1;
	}
	ssh_key key = sudo::key_file::unlock(*text, *old_passphrase);
	if (key == nullptr) {
		sudo::passphrase::forget(*old_passphrase);
		say_error("wrong passphrase");
		return 1;
	}
	auto passphrase = new_passphrase(left_over);
	const auto changed = passphrase ? openssh_key::encrypted(key, *passphrase, openssh_key::ROUNDS) : std::nullopt;
	ssh_key_free(key);
	if (passphrase) {
		sudo::passphrase::forget(*passphrase);
	}
	if (!changed) {
		sudo::passphrase::forget(*old_passphrase);
		return 1;
	}
	std::optional<std::uint32_t> code;
	if (entry.clearance >= qos::runtime::clearance()) {
		code = write_file(key_path, *changed) ? 0u : 1u;
	} else {	// through sudo, with the file's clearance, unlocked with the old passphrase
		auto input = *old_passphrase + '\n' + *changed;
		const auto clearance = std::to_string(entry.clearance);
		const auto file = "/" + key_path;
		const auto self = "/" + std::string{qos::runtime::program_name()};
		const std::array<std::string_view, 7> arguments{"-c"sv, clearance, "-k"sv, file, self, "--store"sv, file};
		code = run_with_input(SUDO, arguments, input, qos::run::CALLERS_STREAMS, qos::run::CALLERS_CLEARANCE);
		sudo::passphrase::forget(input);
	}
	sudo::passphrase::forget(*old_passphrase);
	if (code != 0u) {
		say_error("can't write /" + key_path);
		return 1;
	}
	qos::runtime::println("sudokey: the passphrase of /{} is changed", key_path);
	return 0;
}

std::uint32_t store(const Options &options)
{
	std::string text;
	char buffer[4096];
	for (std::uint32_t got; (got = qos::runtime::stream::in().read(buffer)) != 0;) {
		text.append(buffer, got);
	}
	const bool is_key = text.starts_with("-----BEGIN OPENSSH PRIVATE KEY-----");
	if (!is_key || !write_file(qos::runtime::paths::fs_path(options.key), text)) {
		say_error("can't store the key in " + options.key);
		return 1;
	}
	return 0;
}

} // namespace sudokey::detail

int main()
{
	namespace detail = sudokey::detail;
	const auto options = detail::options_of(qos::runtime::arguments());
	if (!options) {
		qos::runtime::println(qos::runtime::stream::err(),
			"usage: sudokey [-c CLEARANCE] [-t TERMINAL] [-k KEYFILE] | sudokey --store KEYFILE");
		return 2;
	}
	ssh_init();
	switch (options->mode) {
	case detail::Mode::MAKE:
		return static_cast<int>(detail::make(*options));
	case detail::Mode::STORE:
		return static_cast<int>(detail::store(*options));
	}
	return 2;
}
