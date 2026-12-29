// signinfo FILE...: each file's signature (Docs/Signing.md), checked against
// this machine's etc/trusted_keys: whether it is valid, the key's kind and
// id, and what it allows the program. Exits with 0 if every file is validly
// signed, else 1.
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/signed_file.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

namespace signinfo::detail {

namespace signed_file = qos::signed_file;

struct Close {
	void operator()(std::FILE *file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, Close>;
using Keys = std::vector<signed_file::TrustedKey>;

bool read_at(const File &file, const std::uint64_t offset, const std::span<std::uint8_t> into)
{
	return fseeko(file.get(), static_cast<off_t>(offset), SEEK_SET) == 0
		&& std::fread(into.data(), 1, into.size(), file.get()) == into.size();
}

// Only while the key file is of clearance 0, as QKernel and sbin/update take it
std::optional<Keys> trusted_keys()
{
	fs::Entry entry;
	if (!fs::status("etc/trusted_keys", entry) || entry.clearance != programs::CLEARANCE_SYSTEM) {
		return std::nullopt;
	}
	const File file{std::fopen("/etc/trusted_keys", "rb")};
	std::string text(entry.size, '\0');
	if (file == nullptr || std::fread(text.data(), 1, text.size(), file.get()) != text.size()) {
		return std::nullopt;
	}
	Keys keys(signed_file::parse_keys(text, {}).keys);
	static_cast<void>(signed_file::parse_keys(text, keys));
	return keys;
}

std::string hex(const signed_file::KeyId &id)
{
	std::string text;
	for (const auto byte : id) {
		text += fmt::format("{:02x}", byte);
	}
	return text;
}

struct Signature {
	signed_file::Check check;
	signed_file::Trailer trailer;	// not for UNSIGNED
	signed_file::KeyKind kind;	// not for UNSIGNED and UNKNOWN_KEY
};

// The content is read block by block: a program can be larger than what is free
std::expected<Signature, std::string_view> signature_of(const std::string &path, const Keys &keys)
{
	constexpr std::string_view UNREADABLE = "can't be read";
	struct stat status;
	if (stat(path.c_str(), &status) != 0) {
		return std::unexpected("no such file");
	}
	if (!S_ISREG(status.st_mode)) {
		return std::unexpected("not a file");
	}
	const File file{std::fopen(path.c_str(), "rb")};
	if (file == nullptr) {
		return std::unexpected(UNREADABLE);
	}
	const auto size = static_cast<std::uint64_t>(status.st_size);
	Signature found{};
	found.check = signed_file::Check::UNSIGNED;
	if (size < signed_file::TRAILER_BYTES) {
		return found;
	}
	std::vector<std::uint8_t> tail(signed_file::TRAILER_BYTES);
	if (!read_at(file, size - tail.size(), tail)) {
		return std::unexpected(UNREADABLE);
	}
	const auto trailer = signed_file::trailer_of(tail, size);
	if (!trailer) {
		return found;
	}
	found.trailer = *trailer;
	const auto *const key = signed_file::find_key(keys, trailer->key_id, true);
	if (key == nullptr) {
		found.check = signed_file::Check::UNKNOWN_KEY;
		return found;
	}
	found.kind = key->kind;
	std::vector<std::uint8_t> table(signed_file::table_bytes(trailer->content_size));
	if (!read_at(file, trailer->content_size, table)) {
		return std::unexpected(UNREADABLE);
	}
	if (!signed_file::is_signed_by(*trailer, table, key->key)) {
		found.check = signed_file::Check::BAD_SIGNATURE;
		return found;
	}
	std::vector<std::uint8_t> block(signed_file::BLOCK_BYTES);
	for (std::uint32_t i = 0; i < signed_file::block_count(trailer->content_size); ++i) {
		const auto offset = std::uint64_t{i} * signed_file::BLOCK_BYTES;
		const auto bytes = std::span{block}.first(
			static_cast<std::size_t>(std::min<std::uint64_t>(block.size(), trailer->content_size - offset)));
		if (!read_at(file, offset, bytes)) {
			return std::unexpected(UNREADABLE);
		}
		const auto hash = signed_file::block_hash(bytes);
		if (!std::ranges::equal(hash, std::span{table}.subspan(std::size_t{i} * hash.size(), hash.size()))) {
			found.check = signed_file::Check::CHANGED;
			return found;
		}
	}
	found.check = signed_file::Check::VALID;
	return found;
}

std::string describe(const Signature &signature)
{
	const auto id = hex(signature.trailer.key_id);
	const std::string_view kind = signature.kind == signed_file::KeyKind::RELEASE ? "release" : "development";
	switch (signature.check) {
	case signed_file::Check::VALID:
		return fmt::format("valid, {} key {}{}", kind, id,
			(signature.trailer.permissions & signed_file::WRITABLE_CODE) != 0 ? std::string_view{", may write code (JIT)"} : std::string_view{});
	case signed_file::Check::UNSIGNED:
		return std::string{signed_file::describe(signature.check)};
	case signed_file::Check::UNKNOWN_KEY:
		return fmt::format("{}, key {}", signed_file::describe(signature.check), id);
	default:
		return fmt::format("{}, {} key {}", signed_file::describe(signature.check), kind, id);
	}
}

} // namespace signinfo::detail

int main()
{
	const auto paths = qos::runtime::arguments();
	if (paths.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: signinfo FILE...");
		return 1;
	}
	const auto keys = signinfo::detail::trusted_keys();
	if (!keys) {
		qos::runtime::println(qos::runtime::stream::err(), "signinfo: no etc/trusted_keys that requires clearance 0: no key is trusted");
	}
	int result = 0;
	for (const std::string_view path : paths) {
		const auto signature = signinfo::detail::signature_of(std::string{path}, keys.value_or(signinfo::detail::Keys{}));
		if (!signature) {
			qos::runtime::println(qos::runtime::stream::err(), "signinfo: {}: {}", path, signature.error());
			result = 1;
			continue;
		}
		qos::runtime::println("{}: {}", path, signinfo::detail::describe(*signature));
		if (signature->check != qos::signed_file::Check::VALID) {
			result = 1;
		}
	}
	return result;
}
