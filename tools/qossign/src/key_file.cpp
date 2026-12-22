// QOS's signing keys on the build machine (see key_file.h)
#include "key_file.h"
#include "host_files.h"

#include "../../../third_party/monocypher/src/monocypher.h"

#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <sys/random.h>

namespace qossign::key_file::detail {

constexpr std::array<std::uint8_t, 8> MAGIC = {'Q', 'O', 'S', 'K', 'E', 'Y', '1', '\n'};
constexpr std::uint32_t ARGON2_BLOCKS = 65536;	// of 1KB: 64MB
constexpr std::uint32_t ARGON2_PASSES = 3;

struct File {
	std::array<std::uint8_t, 8> magic;
	std::uint8_t kind;
	std::uint8_t is_encrypted;
	std::array<std::uint8_t, 6> reserved;
	std::array<std::uint8_t, 16> salt;
	std::array<std::uint8_t, 24> nonce;
	std::array<std::uint8_t, 16> mac;
	std::array<std::uint8_t, 32> seed;
	qos::signed_file::PublicKey public_key;
};
static_assert(sizeof(File) == 136);
constexpr std::size_t HEADER_BYTES = offsetof(File, salt);

bool random_bytes(const std::span<std::uint8_t> into)
{
	std::size_t done = 0;
	while (done < into.size()) {
		const auto got = ::getrandom(into.data() + done, into.size() - done, 0);
		if (got <= 0) {
			return false;
		}
		done += static_cast<std::size_t>(got);
	}
	return true;
}

// The key that encrypts the seed: Argon2id of the passphrase and salt
std::array<std::uint8_t, 32> key_of(const std::string &passphrase, const std::array<std::uint8_t, 16> &salt)
{
	std::array<std::uint8_t, 32> key{};
	const auto work_area = std::make_unique<std::uint8_t[]>(std::size_t{ARGON2_BLOCKS} * 1024);
	const crypto_argon2_config config{CRYPTO_ARGON2_ID, ARGON2_BLOCKS, ARGON2_PASSES, 1};
	const crypto_argon2_inputs inputs{reinterpret_cast<const std::uint8_t *>(passphrase.data()), salt.data(),
		static_cast<std::uint32_t>(passphrase.size()), static_cast<std::uint32_t>(salt.size())};
	crypto_argon2(key.data(), static_cast<std::uint32_t>(key.size()), work_area.get(), config, inputs, crypto_argon2_no_extras);
	crypto_wipe(work_area.get(), std::size_t{ARGON2_BLOCKS} * 1024);
	return key;
}

// The additional data the MAC covers: the header and the public key
std::array<std::uint8_t, HEADER_BYTES + 32> additional_data(const File &file)
{
	std::array<std::uint8_t, HEADER_BYTES + 32> data{};
	std::memcpy(data.data(), &file, HEADER_BYTES);
	std::memcpy(data.data() + HEADER_BYTES, file.public_key.data(), 32);
	return data;
}

std::optional<File> read_file(const std::string &path)
{
	const auto bytes = host_files::read(path);
	File file{};
	if (!bytes || bytes->size() != sizeof(File)) {
		return std::nullopt;
	}
	std::memcpy(&file, bytes->data(), sizeof(File));
	if (file.magic != MAGIC || file.kind > 1 || file.is_encrypted > 1) {
		return std::nullopt;
	}
	return file;
}

} // namespace qossign::key_file::detail

namespace qossign::key_file {

bool make(const qos::signed_file::KeyKind kind, const std::string &path, const std::string &passphrase)
{
	detail::File file{};
	file.magic = detail::MAGIC;
	file.kind = static_cast<std::uint8_t>(kind);
	file.is_encrypted = kind == qos::signed_file::KeyKind::RELEASE ? 1 : 0;
	std::array<std::uint8_t, 32> seed{};
	if (!detail::random_bytes(seed)) {
		return false;
	}
	file.seed = seed;	// crypto_eddsa_key_pair wipes its seed: keep a copy
	qos::signed_file::SecretKey secret{};
	crypto_eddsa_key_pair(secret.data(), file.public_key.data(), seed.data());
	crypto_wipe(secret.data(), secret.size());
	if (file.is_encrypted != 0) {
		if (!detail::random_bytes(file.salt) || !detail::random_bytes(file.nonce)) {
			return false;
		}
		auto key = detail::key_of(passphrase, file.salt);
		const auto data = detail::additional_data(file);
		std::array<std::uint8_t, 32> encrypted{};
		crypto_aead_lock(encrypted.data(), file.mac.data(), key.data(), file.nonce.data(), data.data(), data.size(),
			file.seed.data(), file.seed.size());
		crypto_wipe(key.data(), key.size());
		file.seed = encrypted;
	}
	const bool written = host_files::replace(path, std::span{reinterpret_cast<const std::uint8_t *>(&file), sizeof(file)}, 0600);
	crypto_wipe(&file, sizeof(file));
	return written;
}

std::optional<Public> read_public(const std::string &path)
{
	const auto file = detail::read_file(path);
	if (!file) {
		return std::nullopt;
	}
	return Public{static_cast<qos::signed_file::KeyKind>(file->kind), file->is_encrypted != 0, file->public_key};
}

std::optional<Key> unlock(const std::string &path, const std::string &passphrase)
{
	auto file = detail::read_file(path);
	if (!file) {
		return std::nullopt;
	}
	std::array<std::uint8_t, 32> seed = file->seed;
	if (file->is_encrypted != 0) {
		auto key = detail::key_of(passphrase, file->salt);
		const auto data = detail::additional_data(*file);
		const bool is_genuine = crypto_aead_unlock(seed.data(), file->mac.data(), key.data(), file->nonce.data(),
			data.data(), data.size(), file->seed.data(), file->seed.size()) == 0;
		crypto_wipe(key.data(), key.size());
		if (!is_genuine) {
			return std::nullopt;
		}
	}
	Key key{static_cast<qos::signed_file::KeyKind>(file->kind), {}, {}};
	crypto_eddsa_key_pair(key.secret.data(), key.public_key.data(), seed.data());
	const bool is_whole = key.public_key == file->public_key;	// a seed that doesn't fit its public key: damaged
	crypto_wipe(&*file, sizeof(*file));
	if (!is_whole) {
		forget(key);
		return std::nullopt;
	}
	return key;
}

void forget(Key &key)
{
	crypto_wipe(key.secret.data(), key.secret.size());
}

} // namespace qossign::key_file
