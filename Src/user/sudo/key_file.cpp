#include "key_file.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/user.h"

#include <cstdint>
#include <span>

// 0 with a module userenv of before users: sudo starts there too
namespace userenv {
[[gnu::weak, gnu::nodirect_extern_access]] std::uint32_t user_text(std::uint32_t uid, UserText which, std::span<char> buffer);
} // namespace userenv

namespace sudo::key_file {

std::string users_path(const std::string_view name)
{
	return "/users/" + std::string{name} + ".key";
}

std::string own_path()
{
	if (&userenv::user_text != nullptr) {
		const auto uid = qos::runtime::user_id();
		std::string name(userenv::user_text(uid, userenv::UserText::NAME, {}), '\0');
		userenv::user_text(uid, userenv::UserText::NAME, name);
		if (const auto path = users_path(name); !name.empty() && fs::exists(qos::runtime::paths::fs_path(path))) {
			return path;
		}
	}
	return std::string{DEFAULT_PATH};
}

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
