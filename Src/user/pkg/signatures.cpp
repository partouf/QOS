// A manifest's signature (see signatures.h)
#include "signatures.h"
#include "files.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/signed_file.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace pkg::signatures::detail {

namespace signed_file = qos::signed_file;

constexpr std::string_view KEY_FILE = "etc/trusted_keys";

// The trusted keys, read once; nullopt if the key file isn't of clearance 0
const std::optional<std::vector<signed_file::TrustedKey>> &trusted_keys()
{
	static const auto keys = []() -> std::optional<std::vector<signed_file::TrustedKey>> {
		fs::Entry entry;
		if (!fs::status(KEY_FILE, entry) || entry.clearance != programs::CLEARANCE_SYSTEM) {
			return std::nullopt;
		}
		const auto text = files::read_whole(KEY_FILE);
		if (!text) {
			return std::nullopt;
		}
		std::vector<signed_file::TrustedKey> found(signed_file::parse_keys(*text, {}).keys);
		static_cast<void>(signed_file::parse_keys(*text, found));
		return found;
	}();
	return keys;
}

} // namespace pkg::signatures::detail

namespace pkg::signatures {

std::expected<void, std::string> check(const std::string_view manifest, const std::string_view signature)
{
	namespace signed_file = qos::signed_file;
	const auto &keys = detail::trusted_keys();
	if (!keys) {
		return std::unexpected("no etc/trusted_keys that requires clearance 0");
	}
	if (signature.size() != signed_file::table_bytes(static_cast<std::uint32_t>(manifest.size())) + signed_file::TRAILER_BYTES
		|| manifest.size() > UINT32_MAX) {
		return std::unexpected("manifest.sig isn't a signature of this manifest (its size)");
	}
	std::vector<std::uint8_t> signed_bytes;
	signed_bytes.reserve(manifest.size() + signature.size());
	signed_bytes.insert(signed_bytes.end(), manifest.begin(), manifest.end());
	signed_bytes.insert(signed_bytes.end(), signature.begin(), signature.end());
	const bool accepts_development = std::ranges::any_of(*keys,
		[](const signed_file::TrustedKey &key) { return key.kind == signed_file::KeyKind::DEVELOPMENT; });
	const auto checked = signed_file::check(signed_bytes, *keys, accepts_development);
	if (checked.check != signed_file::Check::VALID) {
		return std::unexpected(std::string{signed_file::describe(checked.check)});
	}
	if (checked.content_size != manifest.size()) {
		return std::unexpected("manifest.sig signs other content");
	}
	return {};
}

} // namespace pkg::signatures
