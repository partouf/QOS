// Signed files (see qos/signed_file.h, Docs/Signing.md)
#include "qos/signed_file.h"

#include "../../../third_party/monocypher/src/monocypher.h"

#include <cstring>

namespace qos::signed_file {

namespace detail {

bool is_blank(const char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

std::string_view trimmed(std::string_view text)
{
	while (!text.empty() && is_blank(text.front())) {
		text.remove_prefix(1);
	}
	while (!text.empty() && is_blank(text.back())) {
		text.remove_suffix(1);
	}
	return text;
}

int hex_digit(const char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

bool parse_hex(const std::string_view text, PublicKey &key)
{
	if (text.size() != key.size() * 2) {
		return false;
	}
	for (std::size_t i = 0; i < key.size(); ++i) {
		const int high = hex_digit(text[2 * i]);
		const int low = hex_digit(text[2 * i + 1]);
		if (high < 0 || low < 0) {
			return false;
		}
		key[i] = static_cast<std::uint8_t>(high * 16 + low);
	}
	return true;
}

// One line of the key file: a key, nothing (empty, a comment) or bad
enum class Line : std::uint8_t { KEY, NOTHING, BAD };
Line parse_line(const std::string_view raw, TrustedKey &key)
{
	const auto line = trimmed(raw);
	if (line.empty() || line.front() == '#') {
		return Line::NOTHING;
	}
	std::size_t gap = 0;
	while (gap < line.size() && !is_blank(line[gap])) {
		++gap;
	}
	const auto word = line.substr(0, gap);
	if (word == "release") {
		key.kind = KeyKind::RELEASE;
	} else if (word == "development") {
		key.kind = KeyKind::DEVELOPMENT;
	} else {
		return Line::BAD;
	}
	if (!parse_hex(trimmed(line.substr(gap)), key.key)) {
		return Line::BAD;
	}
	key.id = key_id_of(key.key);
	return Line::KEY;
}

// The bytes of a block of content
std::span<const std::uint8_t> block_of(const std::span<const std::uint8_t> content, const std::uint32_t block)
{
	const auto offset = std::size_t{block} * BLOCK_BYTES;
	const auto length = content.size() - offset < BLOCK_BYTES ? content.size() - offset : std::size_t{BLOCK_BYTES};
	return content.subspan(offset, length);
}

} // namespace detail

std::optional<Trailer> trailer_of(const std::span<const std::uint8_t> tail, const std::uint64_t file_size)
{
	if (tail.size() != TRAILER_BYTES || file_size < TRAILER_BYTES) {
		return std::nullopt;
	}
	Trailer trailer;
	std::memcpy(&trailer, tail.data(), TRAILER_BYTES);
	if (trailer.magic != MAGIC || trailer.version != VERSION || trailer.block_bytes != BLOCK_BYTES
		|| (trailer.permissions & ~KNOWN_PERMISSIONS) != 0 || signed_size(trailer.content_size) != file_size) {
		return std::nullopt;
	}
	return trailer;
}

BlockHash block_hash(const std::span<const std::uint8_t> block)
{
	BlockHash hash;
	crypto_blake2b(hash.data(), hash.size(), block.data(), block.size());
	return hash;
}

Digest digest_of(const Trailer &trailer, const std::span<const std::uint8_t> table)
{
	std::uint8_t head[SIGNED_BYTES];
	std::memcpy(head, &trailer, SIGNED_BYTES);
	crypto_blake2b_ctx context;
	crypto_blake2b_init(&context, DIGEST_BYTES);
	crypto_blake2b_update(&context, head, sizeof(head));
	crypto_blake2b_update(&context, table.data(), table.size());
	Digest digest;
	crypto_blake2b_final(&context, digest.data());
	return digest;
}

bool is_signed_by(const Trailer &trailer, const std::span<const std::uint8_t> table, const PublicKey &key)
{
	if (table.size() != table_bytes(trailer.content_size) || key_id_of(key) != trailer.key_id) {
		return false;
	}
	const auto digest = digest_of(trailer, table);
	return crypto_eddsa_check(trailer.signature.data(), key.data(), digest.data(), digest.size()) == 0;
}

KeyId key_id_of(const PublicKey &key)
{
	KeyId id;
	crypto_blake2b(id.data(), id.size(), key.data(), key.size());
	return id;
}

KeyLines parse_keys(std::string_view text, const std::span<TrustedKey> into)
{
	KeyLines lines{0, 0};
	while (!text.empty()) {
		const auto end = text.find('\n');
		const auto line = text.substr(0, end);
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
		TrustedKey key;
		switch (detail::parse_line(line, key)) {
		case detail::Line::KEY:
			if (lines.keys < into.size()) {
				into[lines.keys] = key;
			}
			++lines.keys;
			break;
		case detail::Line::BAD:
			++lines.bad_lines;
			break;
		case detail::Line::NOTHING:
			break;
		}
	}
	return lines;
}

const TrustedKey *find_key(const std::span<const TrustedKey> keys, const KeyId &id, const bool accepts_development)
{
	for (const auto &key : keys) {
		if (key.id == id && (key.kind == KeyKind::RELEASE || accepts_development)) {
			return &key;
		}
	}
	return nullptr;
}

Checked check(const std::span<const std::uint8_t> file, const std::span<const TrustedKey> keys, const bool accepts_development)
{
	const auto trailer = file.size() < TRAILER_BYTES ? std::nullopt : trailer_of(file.last(TRAILER_BYTES), file.size());
	if (!trailer) {
		return {Check::UNSIGNED, static_cast<std::uint32_t>(file.size()), KeyKind::RELEASE, 0};
	}
	const auto content = file.first(trailer->content_size);
	const auto table = file.subspan(trailer->content_size, table_bytes(trailer->content_size));
	const auto *const key = find_key(keys, trailer->key_id, accepts_development);
	if (key == nullptr) {
		return {Check::UNKNOWN_KEY, trailer->content_size, KeyKind::RELEASE, 0};
	}
	if (!is_signed_by(*trailer, table, key->key)) {
		return {Check::BAD_SIGNATURE, trailer->content_size, key->kind, 0};
	}
	for (std::uint32_t block = 0; block < block_count(trailer->content_size); ++block) {
		const auto hash = block_hash(detail::block_of(content, block));
		if (std::memcmp(hash.data(), table.data() + std::size_t{block} * BLOCK_HASH_BYTES, BLOCK_HASH_BYTES) != 0) {
			return {Check::CHANGED, trailer->content_size, key->kind, 0};
		}
	}
	return {Check::VALID, trailer->content_size, key->kind, trailer->permissions};
}

std::string_view describe(const Check check)
{
	switch (check) {
	case Check::VALID: return "signed";
	case Check::UNSIGNED: return "not signed";
	case Check::UNKNOWN_KEY: return "signed with a key that isn't trusted";
	case Check::BAD_SIGNATURE: return "its signature doesn't match";
	case Check::CHANGED: return "changed after it was signed";
	}
	return "?";
}

void sign(const std::span<const std::uint8_t> content, const SecretKey &secret_key, const std::span<std::uint8_t> table,
	Trailer &trailer, const std::uint32_t permissions)
{
	const auto size = static_cast<std::uint32_t>(content.size());
	for (std::uint32_t block = 0; block < block_count(size); ++block) {
		const auto hash = block_hash(detail::block_of(content, block));
		std::memcpy(table.data() + std::size_t{block} * BLOCK_HASH_BYTES, hash.data(), BLOCK_HASH_BYTES);
	}
	PublicKey public_key;
	std::memcpy(public_key.data(), secret_key.data() + (SECRET_KEY_BYTES - PUBLIC_KEY_BYTES), PUBLIC_KEY_BYTES);
	trailer = Trailer{};
	trailer.magic = MAGIC;
	trailer.version = VERSION;
	trailer.content_size = size;
	trailer.block_bytes = BLOCK_BYTES;
	trailer.permissions = permissions;
	trailer.key_id = key_id_of(public_key);
	const auto digest = digest_of(trailer, table.first(table_bytes(size)));
	crypto_eddsa_sign(trailer.signature.data(), secret_key.data(), digest.data(), digest.size());
}

} // namespace qos::signed_file
