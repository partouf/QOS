#include "host_key.h"

#include "../sudod/client.h"

#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <string>

namespace sshd::host_key::detail {

ssh_key load(const std::string &file)
{
	ssh_key key = nullptr;
	return ssh_pki_import_privkey_file(file.c_str(), nullptr, nullptr, nullptr, &key) == SSH_OK ? key : nullptr;
}

// Whether sudod says there is a key now. The boot starts it after sshd
bool ask_sudod()
{
	constexpr std::uint32_t LOOK = 100000;	// microseconds
	constexpr std::uint32_t LOOKS = 100;
	for (std::uint32_t i = 0; i < LOOKS; ++i) {
		sudod::client::Connection sudod;
		if (sudod.is_open()) {
			sudod.send(sudo::protocol::Kind::HOST_KEY, {});
			const auto answer = sudod.receive();
			return answer && answer->kind == sudo::protocol::Kind::DONE;
		}
		qos::runtime::rest(LOOK);
	}
	return false;
}

} // namespace sshd::host_key::detail

namespace sshd::host_key {

ssh_key load_or_make(const std::string_view path)
{
	const std::string file{path};
	if (const auto key = detail::load(file); key != nullptr) {
		return key;
	}
	if (detail::ask_sudod()) {
		if (const auto key = detail::load(file); key != nullptr) {
			qos::runtime::println("sshd: a new host key in {}", path);
			return key;
		}
	}
	ssh_key key = nullptr;
	if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key) != SSH_OK) {
		return nullptr;
	}
	qos::runtime::println(qos::runtime::stream::err(), "sshd: no host key in {}: one for this run only", path);
	return key;
}

} // namespace sshd::host_key
