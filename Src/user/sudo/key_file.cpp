#include "key_file.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

namespace sudo::key_file {

std::optional<std::string> read(const std::string_view path)
{
	const auto fs_path = qos::runtime::paths::fs_path(path);
	const auto size = fs::size(fs_path);
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string text(size, '\0');
	if (fs::read(fs_path, 0, text) != size) {
		return std::nullopt;
	}
	return text;
}

ssh_key unlock(const std::string &text, const std::string &passphrase)
{
	ssh_key key = nullptr;
	if (ssh_pki_import_privkey_base64(text.c_str(), passphrase.c_str(), nullptr, nullptr, &key) != SSH_OK) {
		ssh_key_free(key);
		return nullptr;
	}
	return key;
}

} // namespace sudo::key_file
