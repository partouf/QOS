#include "ssh_logins.h"
#include "ssh_proof.h"
#include "users_files.h"

#include "../sshd/authorized_keys.h"
#include "../sshd/libssh_internals.h"

#include "qos/modules/programs.h"

#include <algorithm>
#include <string_view>
#include <vector>

namespace sudod::ssh_logins::detail {

constexpr std::string_view SSHD = "sbin/sshd";

std::vector<std::string> used_connections;

bool is_sshd(const std::uint32_t program)
{
	for (std::uint32_t place = 0; place < programs::places(); ++place) {
		programs::Info info{};
		if (programs::info(place, info) && info.number == program && info.state == programs::INFO_RUNNING) {
			return info.name_view() == SSHD;
		}
	}
	return false;
}

ssh_string string_of(const std::string_view text)
{
	const auto string = ssh_string_new(text.size());
	if (string != nullptr) {
		ssh_string_fill(string, text.data(), text.size());
	}
	return string;
}

ssh_key key_of(const std::string_view blob)
{
	const auto string = string_of(blob);
	ssh_key key = nullptr;
	if (string != nullptr && ssh_pki_import_pubkey_blob(string, &key) != SSH_OK) {
		key = nullptr;
	}
	ssh_string_free(string);
	return key;
}

bool has_signed(const ssh_key key, const std::string_view text, const std::string_view signature_blob)
{
	const auto session = ssh_new();	// for its rules on which keys are too short
	const auto blob = string_of(signature_blob);
	ssh_signature signature = nullptr;
	const bool fits = session != nullptr && blob != nullptr && ssh_pki_import_signature_blob(blob, key, &signature) == SSH_OK
		&& ssh_pki_signature_verify(session, signature, key, reinterpret_cast<const unsigned char *>(text.data()), text.size()) == SSH_OK;
	ssh_signature_free(signature);
	ssh_string_free(blob);
	ssh_free(session);
	return fits;
}

} // namespace sudod::ssh_logins::detail

namespace sudod::ssh_logins {

std::expected<std::string, std::string> proven_user(const std::uint32_t caller, const sudo::protocol::SshLogin &login)
{
	if (!detail::is_sshd(caller)) {
		return std::unexpected{"only for sbin/sshd"};
	}
	const auto proof = ssh_proof::read(login.signed_text);
	if (!proof) {
		return std::unexpected{"not a login that was signed"};
	}
	const auto path = users_files::ssh_keys(proof->name);
	const auto key = detail::key_of(proof->key);
	const bool is_users = key != nullptr && users_files::is_ours(path) && sshd::authorized_keys::contains("/" + path, key);
	const bool fits = is_users && detail::has_signed(key, login.signed_text, login.signature);
	ssh_key_free(key);
	if (!fits) {
		return std::unexpected{"not signed by a key of " + proof->name};
	}
	if (std::ranges::contains(detail::used_connections, proof->connection)) {
		return std::unexpected{"this connection's signature was used before"};
	}
	detail::used_connections.push_back(proof->connection);
	return proof->name;
}

} // namespace sudod::ssh_logins
