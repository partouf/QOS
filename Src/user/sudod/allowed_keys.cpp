#include "allowed_keys.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <charconv>
#include <cstddef>
#include <vector>

namespace sudod::allowed_keys::detail {

// The next blank-separated field of line from at (at moves past it)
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

std::optional<std::uint32_t> clearance_of(const std::string_view text)
{
	std::uint32_t clearance{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), clearance);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size() || clearance < programs::CLEARANCE_DAEMONS
		|| clearance > programs::CLEARANCE_LOWEST) {
		return std::nullopt;
	}
	return clearance;
}

// The line's allowance if it lists key
std::optional<Allowance> allowance_in(const std::string_view line, const ssh_key key)
{
	std::size_t at = 0;
	const auto clearance = clearance_of(field(line, at));
	const std::string type{field(line, at)};
	const std::string base64{field(line, at)};
	if (!clearance || type.empty() || base64.empty()) {
		return std::nullopt;
	}
	const auto key_type = ssh_key_type_from_name(type.c_str());
	ssh_key listed = nullptr;
	if (key_type == SSH_KEYTYPE_UNKNOWN || ssh_pki_import_pubkey_base64(base64.c_str(), key_type, &listed) != SSH_OK) {
		return std::nullopt;
	}
	const bool is_same = ssh_key_cmp(listed, key, SSH_KEY_CMP_PUBLIC) == 0;
	ssh_key_free(listed);
	if (!is_same) {
		return std::nullopt;
	}
	auto comment = line.substr(std::min(line.find_first_not_of(" \t", at), line.size()));
	return Allowance{*clearance, std::string{comment}};
}

} // namespace sudod::allowed_keys::detail

namespace sudod::allowed_keys {

std::optional<Allowance> find(const std::string_view path, const ssh_key key, std::string &why)
{
	fs::Entry entry{};
	if (!fs::status(path, entry) || entry.type != fs::Type::REGULAR) {
		why = "no key list (/" + std::string{path} + ")";
		return std::nullopt;
	}
	if (entry.clearance > programs::CLEARANCE_DAEMONS) {
		why = "/" + std::string{path} + " requires clearance " + std::to_string(entry.clearance) + ", not 2 or lower: not used";
		return std::nullopt;
	}
	std::vector<char> text(entry.size);
	fs::Entry after{};
	// what was read must be the file the clearance was checked of: not one put
	// there meanwhile
	if (fs::read(path, 0, text) != entry.size || !fs::status(path, after) || after.clearance != entry.clearance
		|| after.size != entry.size) {
		why = "can't read /" + std::string{path} + " as it was checked";
		return std::nullopt;
	}
	std::string_view rest{text.data(), text.size()};
	while (!rest.empty()) {
		const auto end = std::min(rest.find('\n'), rest.size());
		auto line = rest.substr(0, end);
		rest.remove_prefix(std::min(end + 1, rest.size()));
		while (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		if (line.empty() || line.front() == '#') {
			continue;
		}
		if (auto found = detail::allowance_in(line, key)) {
			return found;
		}
	}
	why = "the key isn't listed in /" + std::string{path};
	return std::nullopt;
}

} // namespace sudod::allowed_keys
