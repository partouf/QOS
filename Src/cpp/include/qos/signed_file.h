#pragma once

// Signed files (Docs/Signing.md): the trailer QOS appends to a module, a
// program or a library, the trusted key file, and checking and making
// signatures. Shared by QKernel, sbin/update, the host tool qossign and
// the host tests (Src/cpp/signing/signed_file.cpp, with Monocypher); only
// standard headers, nothing that allocates.
//
// A signed file is: content (N bytes) | block table | trailer. The block
// table holds the BLAKE2b hash (BLOCK_HASH_BYTES) of every BLOCK_BYTES of
// the content, the last block shorter. The signature (Monocypher's EdDSA)
// is over the BLAKE2b-512 digest of the trailer's first SIGNED_BYTES
// followed by the table.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qos::signed_file {

constexpr std::uint32_t VERSION = 1;
constexpr std::uint32_t BLOCK_BYTES = 4096;
constexpr std::uint32_t BLOCK_HASH_BYTES = 32;
constexpr std::uint32_t PUBLIC_KEY_BYTES = 32;
constexpr std::uint32_t SECRET_KEY_BYTES = 64;	// Monocypher's: the seed, then the public key
constexpr std::uint32_t SIGNATURE_BYTES = 64;
constexpr std::uint32_t KEY_ID_BYTES = 8;
constexpr std::uint32_t DIGEST_BYTES = 64;
constexpr std::array<std::uint8_t, 8> MAGIC = {'Q', 'O', 'S', '-', 'S', 'I', 'G', 'N'};

using PublicKey = std::array<std::uint8_t, PUBLIC_KEY_BYTES>;
using SecretKey = std::array<std::uint8_t, SECRET_KEY_BYTES>;
using KeyId = std::array<std::uint8_t, KEY_ID_BYTES>;
using Signature = std::array<std::uint8_t, SIGNATURE_BYTES>;
using BlockHash = std::array<std::uint8_t, BLOCK_HASH_BYTES>;
using Digest = std::array<std::uint8_t, DIGEST_BYTES>;

// At the very end of a signed file, little-endian
struct Trailer {
	std::array<std::uint8_t, 8> magic;	// MAGIC
	std::uint32_t version;			// VERSION
	std::uint32_t content_size;		// N: the bytes before the block table
	std::uint32_t block_bytes;		// BLOCK_BYTES
	std::uint32_t permissions;		// what the signer allows the program: bits, below
	KeyId key_id;				// key_id_of(the public key)
	Signature signature;
};
static_assert(sizeof(Trailer) == 96);
constexpr std::uint32_t TRAILER_BYTES = sizeof(Trailer);
constexpr std::uint32_t SIGNED_BYTES = offsetof(Trailer, signature);	// of the trailer, with the table

// Permission: memory writable and executable at once, for a JIT compiler
constexpr std::uint32_t WRITABLE_CODE = 1u << 0;
constexpr std::uint32_t KNOWN_PERMISSIONS = WRITABLE_CODE;

// The number of blocks, and the table's bytes, for content_size bytes
constexpr std::uint32_t block_count(const std::uint32_t content_size)
{
	return content_size / BLOCK_BYTES + (content_size % BLOCK_BYTES != 0 ? 1 : 0);
}
constexpr std::uint64_t table_bytes(const std::uint32_t content_size)
{
	return std::uint64_t{block_count(content_size)} * BLOCK_HASH_BYTES;
}
// The whole signed file's size
constexpr std::uint64_t signed_size(const std::uint32_t content_size)
{
	return content_size + table_bytes(content_size) + TRAILER_BYTES;
}

// The trailer in tail (the file's last TRAILER_BYTES) of a file of
// file_size bytes; nullopt if it has none (not signed), or one whose
// version, block size, permissions (unknown ones) or sizes don't fit
std::optional<Trailer> trailer_of(std::span<const std::uint8_t> tail, std::uint64_t file_size);

// The hash of one block of content (BLOCK_BYTES, the last one shorter)
BlockHash block_hash(std::span<const std::uint8_t> block);

// What the signature is over: the trailer's first SIGNED_BYTES and the table
Digest digest_of(const Trailer &trailer, std::span<const std::uint8_t> table);

// Whether trailer's signature, over it and table, is key's
bool is_signed_by(const Trailer &trailer, std::span<const std::uint8_t> table, const PublicKey &key);

// A key's id: its BLAKE2b hash, KEY_ID_BYTES long
KeyId key_id_of(const PublicKey &key);

// The trusted key file (etc/trusted_keys): per line "release HEX" or
// "development HEX" (the public key, 2 * PUBLIC_KEY_BYTES hexadecimal
// digits), spaces or tabs between and around; empty lines and lines
// starting with '#' are ignored, any other line is bad
enum class KeyKind : std::uint8_t {
	RELEASE,
	DEVELOPMENT,
};
struct TrustedKey {
	KeyKind kind;
	PublicKey key;
	KeyId id;
};
struct KeyLines {
	std::size_t keys;	// every key in the text (into has the first ones that fit)
	std::size_t bad_lines;
};
KeyLines parse_keys(std::string_view text, std::span<TrustedKey> into);

// The trusted key whose id is id (development keys only when
// accepts_development); nullptr if none
const TrustedKey *find_key(std::span<const TrustedKey> keys, const KeyId &id, bool accepts_development);

// Checking a file that is in memory as a whole
enum class Check : std::uint8_t {
	VALID,
	UNSIGNED,	// no trailer (or one that doesn't fit the file)
	UNKNOWN_KEY,	// signed with a key that isn't trusted (here)
	BAD_SIGNATURE,	// the signature doesn't match the table
	CHANGED,	// a block's hash doesn't match: the content changed after signing
};
struct Checked {
	Check check;
	std::uint32_t content_size;	// the content's size: the whole file's if it has no trailer
	KeyKind kind;			// VALID: which kind of key signed it
	std::uint32_t permissions;	// VALID: the trailer's, else 0
};
Checked check(std::span<const std::uint8_t> file, std::span<const TrustedKey> keys, bool accepts_development);

// What a check says, for a message ("not signed", ...)
std::string_view describe(Check check);

// Sign content, allowing permissions: its table (table_bytes(content.size()) bytes) and trailer,
// which the caller appends to it in that order. secret_key: Monocypher's
// (crypto_eddsa_key_pair), whose last PUBLIC_KEY_BYTES are the public key.
void sign(std::span<const std::uint8_t> content, const SecretKey &secret_key, std::span<std::uint8_t> table,
	Trailer &trailer, std::uint32_t permissions = 0);

} // namespace qos::signed_file
