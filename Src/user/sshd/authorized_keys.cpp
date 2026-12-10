#include "authorized_keys.h"

#include <stdio.h>

#include <string>

namespace sshd::authorized_keys::detail {

// The next space-separated field of line from at (at moves past it)
std::string_view field(const std::string_view line, std::size_t &at)
{
	while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
		++at;
	}
	const auto start = at;
	while (at < line.size() && line[at] != ' ' && line[at] != '\t') {
		++at;
	}
	return line.substr(start, at - start);
}

// Whether line ("TYPE BASE64 ...") holds key
bool is_key(const std::string_view line, const ssh_key key)
{
	std::size_t at = 0;
	const std::string type{field(line, at)};
	const std::string base64{field(line, at)};
	const auto key_type = ssh_key_type_from_name(type.c_str());
	if (type.empty() || type.front() == '#' || base64.empty() || key_type == SSH_KEYTYPE_UNKNOWN) {
		return false;
	}
	ssh_key listed = nullptr;
	if (ssh_pki_import_pubkey_base64(base64.c_str(), key_type, &listed) != SSH_OK) {
		return false;
	}
	const bool same = ssh_key_cmp(listed, key, SSH_KEY_CMP_PUBLIC) == 0;
	ssh_key_free(listed);
	return same;
}

} // namespace sshd::authorized_keys::detail

namespace sshd::authorized_keys {

bool contains(const std::string_view path, const ssh_key key)
{
	FILE *file = fopen(std::string{path}.c_str(), "r");
	if (file == nullptr) {
		return false;
	}
	bool found = false;
	char line[4096];
	while (!found && fgets(line, sizeof line, file) != nullptr) {
		std::string_view text{line};
		while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
			text.remove_suffix(1);
		}
		found = detail::is_key(text, key);
	}
	fclose(file);
	return found;
}

} // namespace sshd::authorized_keys
