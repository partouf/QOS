#include "host_key.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <string>

namespace sshd::host_key {

ssh_key load_or_make(const std::string_view path)
{
	const std::string file{path};
	ssh_key key = nullptr;
	if (ssh_pki_import_privkey_file(file.c_str(), nullptr, nullptr, nullptr, &key) == SSH_OK) {
		return key;
	}
	if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) != SSH_OK) {
		return nullptr;
	}
	if (ssh_pki_export_privkey_file(key, nullptr, nullptr, nullptr, file.c_str()) != SSH_OK) {
		qos::runtime::println(qos::runtime::stream::err(), "sshd: can't save the new host key in {}", path);
	}
	return key;
}

} // namespace sshd::host_key
