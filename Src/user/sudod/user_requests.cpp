#include "user_requests.h"
#include "allowed_lines.h"

#include "../accounts/changes.h"
#include "../accounts/password_hash.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"

#include <libssh/libssh.h>

#include <string_view>
#include <vector>

namespace sudod::user_requests::detail {

constexpr std::string_view KEYS = "users";
constexpr std::string_view NEW_KEY = "users/.new";
constexpr std::string_view ALLOWED_KEYS = "etc/sudo_allow";
constexpr std::string_view NEW_ALLOWED_KEYS = "etc/sudo.new";
constexpr std::size_t MOST_NAME = 8;	// NAME.key is a name on the QOS volume, at most 12 characters

bool is_administrator(const Caller &caller)
{
	return caller.clearance <= programs::CLEARANCE_PRIVILEGED_USERS;
}

std::string why_not_changed_by(const Caller &caller, const userenv::User &user, const std::string &name,
	const std::string_view current_password)
{
	if (is_administrator(caller)) {
		return {};
	}
	if (caller.uid != user.uid) {
		return "requires clearance 3, or being " + name;
	}
	const auto stored = accounts::text_of(user.uid, userenv::UserText::PASSWORD);
	if (!stored.starts_with(accounts::password_hash::START)) {
		return name + " has no password yet: requires clearance 3";
	}
	return accounts::password_hash::fits(current_password, stored) ? std::string{} : "wrong password";
}

std::string key_path(const std::string_view name)
{
	return std::string{KEYS} + '/' + std::string{name} + ".key";
}

// Whether the file is there and only programs of clearances 0 to 2 can have
// written it
bool is_ours(const std::string_view path)
{
	fs::Entry entry{};
	return fs::status(path, entry) && entry.type == fs::Type::REGULAR && entry.clearance <= programs::CLEARANCE_DAEMONS;
}

// "ssh-ed25519 AAAA...", the public half in a private key file; empty if
// it isn't one
std::string public_key_in(const std::string_view path)
{
	ssh_key key = nullptr;
	if (ssh_pki_import_pubkey_file(("/" + std::string{path}).c_str(), &key) != SSH_OK) {
		return {};
	}
	char *base64 = nullptr;
	std::string text;
	if (ssh_pki_export_pubkey_base64(key, &base64) == SSH_OK) {
		text = std::string{ssh_key_type_to_char(ssh_key_type(key))} + ' ' + base64;
		ssh_string_free_char(base64);
	}
	ssh_key_free(key);
	return text;
}

bool is_encrypted(const std::string &key_text)
{
	ssh_key key = nullptr;
	const bool opens = ssh_pki_import_privkey_base64(key_text.c_str(), nullptr, nullptr, nullptr, &key) == SSH_OK;
	ssh_key_free(key);
	return !opens;
}

// text in a new file at path, of this program's clearance
bool write_new(const std::string_view path, const std::string_view text)
{
	if ((fs::exists(path) && !fs::remove(path)) || !fs::create(path)) {
		return false;
	}
	if (fs::write(path, 0, text) != text.size()) {
		fs::remove(path);
		return false;
	}
	return true;
}

// etc/sudo_allow's text, empty if there is none; nothing if sudod may not go by it
std::optional<std::string> allowances()
{
	if (!fs::exists(ALLOWED_KEYS)) {
		return std::string{};
	}
	if (!is_ours(ALLOWED_KEYS)) {
		return std::nullopt;
	}
	std::string text(fs::size(ALLOWED_KEYS), '\0');
	return fs::read(ALLOWED_KEYS, 0, text) == text.size() ? std::optional{text} : std::nullopt;
}

bool replace_allowances(const std::string_view text)
{
	return write_new(NEW_ALLOWED_KEYS, text) && fs::rename(NEW_ALLOWED_KEYS, ALLOWED_KEYS);
}

std::string change_password(const Caller &caller, const userenv::User &user, const std::vector<std::string> &words)
{
	if (const auto why = why_not_changed_by(caller, user, words[0], words[1]); !why.empty()) {
		return why;
	}
	if (words[2].empty()) {
		return "an empty password";
	}
	const auto hash = accounts::password_hash::make(words[2]);
	if (!hash) {
		return "no randomness or no memory";
	}
	const auto change = userenv::set_user_text(user.uid, userenv::UserText::PASSWORD, *hash);
	return change == userenv::AccountChange::DONE ? std::string{} : accounts::describe(change);
}

std::string change_key(const Caller &caller, const userenv::User &user, const std::vector<std::string> &words)
{
	const auto &name = words[0];
	const auto &text = words[2];
	if (const auto why = why_not_changed_by(caller, user, name, words[1]); !why.empty()) {
		return why;
	}
	if (name.size() > MOST_NAME) {
		return "a name of more than 8 characters has no place for a key (/users/NAME.key)";
	}
	if (!text.starts_with("-----BEGIN OPENSSH PRIVATE KEY-----") || !is_encrypted(text)) {
		return "not a private key in OpenSSH's format, encrypted with a passphrase";
	}
	const auto allowed = allowances();
	if (!allowed) {
		return "/" + std::string{ALLOWED_KEYS} + " can't be read, or doesn't require clearance 2 or lower";
	}
	if ((!fs::exists(KEYS) && !fs::make_directory(KEYS)) || !write_new(NEW_KEY, text)) {
		return "/users can't be written (25 files at most)";
	}
	const auto key = public_key_in(NEW_KEY);
	if (key.empty()) {
		fs::remove(NEW_KEY);
		return "not a private key in OpenSSH's format";
	}
	// another key than was allowed: an administrator has to allow it again.
	// First, so that the old one never stays allowed
	if (allowed_lines::granted_to(*allowed, name) && !allowed_lines::has_key(*allowed, name, key)
		&& !replace_allowances(allowed_lines::without(*allowed, name))) {
		fs::remove(NEW_KEY);
		return "/" + std::string{ALLOWED_KEYS} + " can't be written";
	}
	return fs::rename(NEW_KEY, key_path(name)) ? std::string{} : "/" + key_path(name) + " can't be written";
}

std::string allow(const Caller &caller, const std::vector<std::string> &words)
{
	const auto &name = words[0];
	if (!is_administrator(caller)) {
		return "requires clearance 3";
	}
	const auto allowed = allowances();
	if (!allowed) {
		return "/" + std::string{ALLOWED_KEYS} + " can't be read, or doesn't require clearance 2 or lower";
	}
	const auto before = allowed_lines::granted_to(*allowed, name);
	if (before && *before < caller.clearance) {
		return "the key of " + name + " may grant clearance " + std::to_string(*before) + ", more privilege than yours ("
			+ std::to_string(caller.clearance) + ")";
	}
	if (words[1] == "none") {
		return replace_allowances(allowed_lines::without(*allowed, name)) ? std::string{} : "/etc can't be written";
	}
	const auto clearance = words[1].size() == 1 ? static_cast<std::uint32_t>(words[1][0]) - '0' : programs::CLEARANCE_LOWEST + 1;
	if (clearance < programs::CLEARANCE_DAEMONS || clearance < caller.clearance || clearance > programs::CLEARANCE_LOWEST) {
		return "a clearance from your own (" + std::to_string(caller.clearance) + ", at least 2) to 9, or none";
	}
	const auto path = key_path(name);
	const auto key = is_ours(path) ? public_key_in(path) : std::string{};
	if (key.empty()) {
		return name + " has no key: sudokey -u " + name;
	}
	return replace_allowances(allowed_lines::with(*allowed, name, clearance, key)) ? std::string{} : "/etc can't be written";
}

} // namespace sudod::user_requests::detail

namespace sudod::user_requests {

Caller caller(const std::uint32_t program, const std::uint32_t clearance)
{
	programs::User user{};
	return {clearance, programs::user(program, user) ? std::optional{user.uid} : std::nullopt};
}

std::string carry_out(const Caller &caller, const sudo::protocol::Frame &frame)
{
	using Kind = sudo::protocol::Kind;
	const auto words = sudo::protocol::decode_words(frame.payload);
	if (!words || words->size() != (frame.kind == Kind::ALLOW ? 2u : 3u)) {
		return "a request sudod doesn't know";
	}
	const auto &name = words->front();
	userenv::User user{};
	if (!userenv::find_user(name, user)) {
		return "no such user";
	}
	const auto why = frame.kind == Kind::PASSWORD ? detail::change_password(caller, user, *words)
		: frame.kind == Kind::KEY ? detail::change_key(caller, user, *words) : detail::allow(caller, *words);
	if (why.empty()) {
		if (frame.kind == Kind::ALLOW) {
			qos::runtime::println("sudod: the key of {} may now grant: {}", name, words->back());
		} else {
			qos::runtime::println("sudod: {} of {} changed", frame.kind == Kind::PASSWORD ? "password" : "key", name);
		}
	}
	return why;
}

} // namespace sudod::user_requests
