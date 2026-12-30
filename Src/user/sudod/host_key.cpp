#include "host_key.h"
#include "users_files.h"

#include "qos/modules/fs.h"

#include <libssh/libssh.h>

namespace sudod::host_key::detail {

constexpr std::string_view NEW = "etc/sshd_key.new";	// until it is whole

// A new Ed25519 key's text, empty if none could be made
std::string new_key()
{
	ssh_key key = nullptr;
	if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) != SSH_OK) {
		return {};
	}
	char *exported = nullptr;
	std::string text;
	if (ssh_pki_export_privkey_base64(key, nullptr, nullptr, nullptr, &exported) == SSH_OK) {
		text = exported;
	}
	ssh_string_free_char(exported);
	ssh_key_free(key);
	return text;
}

} // namespace sudod::host_key::detail

namespace sudod::host_key {

std::string make_if_missing()
{
	if (fs::exists(PATH)) {
		return {};
	}
	const auto text = detail::new_key();
	if (text.empty()) {
		return "no host key could be made";
	}
	return users_files::write_new(detail::NEW, text) && fs::rename(detail::NEW, PATH) ? std::string{}
		: "/" + std::string{PATH} + " can't be written";
}

} // namespace sudod::host_key
