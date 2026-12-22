#include "openssh_key.h"

#include "qos/modules/randomness.h"

#include <openssl/evp.h>

#include <cstddef>
#include <vector>

using namespace std::literals;

// libssh's bcrypt_pbkdf (its file bcrypt_pbkdf.c, in libssh.a; not in its
// public headers), the KDF OpenSSH's key format names "bcrypt"
extern "C" int bcrypt_pbkdf(const char *pass, std::size_t pass_length, const std::uint8_t *salt, std::size_t salt_length,
	std::uint8_t *key, std::size_t key_length, unsigned int rounds);

namespace sudokey::openssh_key::detail {

constexpr std::string_view BEGIN = "-----BEGIN OPENSSH PRIVATE KEY-----";
constexpr std::string_view END = "-----END OPENSSH PRIVATE KEY-----";
constexpr std::string_view MAGIC{"openssh-key-v1\0", 15};
constexpr std::size_t SALT = 16;
constexpr std::size_t AES_KEY = 32;
constexpr std::size_t AES_IV = 16;
constexpr std::size_t AES_BLOCK = 16;
constexpr std::size_t LINE = 70;	// base64 characters per line, as ssh-keygen writes them
constexpr std::uint32_t ED25519_STRINGS = 4;	// the private section's: type, public key, private key, comment

using Bytes = std::vector<std::uint8_t>;

void wipe(Bytes &bytes)
{
	for (auto &byte : bytes) {
		static_cast<volatile std::uint8_t &>(byte) = 0;
	}
	bytes.clear();
}

void wipe(char *text)
{
	for (char *c = text; c != nullptr && *c != '\0'; ++c) {
		*static_cast<volatile char *>(c) = '\0';
	}
}

// Reads the binary container's fields, as PROTOCOL.key lays them out
class Reader {
public:
	explicit Reader(const Bytes &bytes) : bytes_{bytes} {}
	bool skip(const std::size_t count)
	{
		if (bytes_.size() - at_ < count) {
			return false;
		}
		at_ += count;
		return true;
	}
	std::optional<std::uint32_t> number()
	{
		if (bytes_.size() - at_ < 4) {
			return std::nullopt;
		}
		const std::uint32_t value = (std::uint32_t{bytes_[at_]} << 24) | (std::uint32_t{bytes_[at_ + 1]} << 16)
			| (std::uint32_t{bytes_[at_ + 2]} << 8) | bytes_[at_ + 3];
		at_ += 4;
		return value;
	}
	// A string (length, bytes): where its bytes start and how many
	std::optional<std::pair<std::size_t, std::size_t>> string()
	{
		const auto length = number();
		const auto start = at_;
		if (!length || !skip(*length)) {
			return std::nullopt;
		}
		return std::pair{start, std::size_t{*length}};
	}
	std::size_t at() const { return at_; }

private:
	const Bytes &bytes_;
	std::size_t at_ = 0;
};

void add_number(Bytes &out, const std::uint32_t value)
{
	for (int shift = 24; shift >= 0; shift -= 8) {
		out.push_back(static_cast<std::uint8_t>(value >> shift));
	}
}

void add_string(Bytes &out, const std::uint8_t *data, const std::size_t size)
{
	add_number(out, static_cast<std::uint32_t>(size));
	out.insert(out.end(), data, data + size);
}

void add_string(Bytes &out, const std::string_view text)
{
	add_string(out, reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
}

// The bytes the PEM-style text holds
std::optional<Bytes> decoded(const std::string_view text)
{
	const auto begin = text.find(BEGIN);
	const auto end = text.find(END);
	if (begin == std::string_view::npos || end == std::string_view::npos || end < begin) {
		return std::nullopt;
	}
	std::string base64;
	for (const char c : text.substr(begin + BEGIN.size(), end - begin - BEGIN.size())) {
		if (c != '\n' && c != '\r' && c != ' ') {
			base64 += c;
		}
	}
	if (base64.size() % 4 != 0) {
		return std::nullopt;
	}
	Bytes bytes(base64.size() / 4 * 3);
	const int count = EVP_DecodeBlock(bytes.data(), reinterpret_cast<const unsigned char *>(base64.data()),
		static_cast<int>(base64.size()));
	if (count < 0) {
		return std::nullopt;
	}
	const auto padding = base64.size() - std::min(base64.find('='), base64.size());
	bytes.resize(static_cast<std::size_t>(count) - padding);	// EVP_DecodeBlock counts '=' as zero bytes
	return bytes;
}

std::string encoded(const Bytes &bytes)
{
	std::string base64(4 * ((bytes.size() + 2) / 3) + 1, '\0');
	const int count = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(base64.data()), bytes.data(), static_cast<int>(bytes.size()));
	base64.resize(static_cast<std::size_t>(count));
	std::string text{BEGIN};
	text += '\n';
	for (std::size_t at = 0; at < base64.size(); at += LINE) {
		text += base64.substr(at, LINE);
		text += '\n';
	}
	text += END;
	text += '\n';
	return text;
}

bool encrypt_in_place(Bytes &bytes, const std::uint8_t *key, const std::uint8_t *iv)
{
	EVP_CIPHER_CTX *context = EVP_CIPHER_CTX_new();
	int length = 0;
	const bool is_done = context != nullptr && EVP_EncryptInit_ex(context, EVP_aes_256_ctr(), nullptr, key, iv) == 1
		&& EVP_EncryptUpdate(context, bytes.data(), &length, bytes.data(), static_cast<int>(bytes.size())) == 1
		&& static_cast<std::size_t>(length) == bytes.size();
	EVP_CIPHER_CTX_free(context);
	return is_done;
}

// The private section (check numbers and the key, unpadded) and the
// public key of libssh's unencrypted container
struct Plain {
	Bytes public_key;
	Bytes private_section;
};

std::optional<Plain> plain_parts(const Bytes &container)
{
	Reader reader{container};
	if (container.size() < MAGIC.size() || !std::equal(MAGIC.begin(), MAGIC.end(), container.begin()) || !reader.skip(MAGIC.size())) {
		return std::nullopt;
	}
	const auto cipher = reader.string();
	const auto kdf = reader.string();
	const auto kdf_options = reader.string();
	const auto keys = reader.number();
	const auto public_key = reader.string();
	const auto private_section = reader.string();
	if (!cipher || !kdf || !kdf_options || keys != 1u || !public_key || !private_section
		|| std::string_view{reinterpret_cast<const char *>(container.data()) + cipher->first, cipher->second} != "none") {
		return std::nullopt;
	}
	Plain plain;
	plain.public_key.assign(container.begin() + public_key->first, container.begin() + public_key->first + public_key->second);
	const Bytes section(container.begin() + private_section->first,
		container.begin() + private_section->first + private_section->second);
	Reader fields{section};
	const auto check = fields.number();
	const bool is_same = check && fields.number() == check;
	for (std::uint32_t i = 0; is_same && i < ED25519_STRINGS; ++i) {
		if (!fields.string()) {
			return std::nullopt;
		}
	}
	if (!is_same) {
		return std::nullopt;
	}
	plain.private_section.assign(section.begin(), section.begin() + fields.at());
	Bytes copy = section;
	wipe(copy);
	return plain;
}

} // namespace sudokey::openssh_key::detail

namespace sudokey::openssh_key {

std::optional<std::string> encrypted(const ssh_key key, const std::string_view passphrase, const std::uint32_t rounds)
{
	if (ssh_key_type(key) != SSH_KEYTYPE_ED25519 || ssh_key_is_private(key) == 0) {
		return std::nullopt;
	}
	char *unprotected = nullptr;
	if (ssh_pki_export_privkey_base64_format(key, nullptr, nullptr, nullptr, &unprotected, SSH_FILE_FORMAT_OPENSSH) != SSH_OK) {
		return std::nullopt;
	}
	auto container = detail::decoded(unprotected);
	detail::wipe(unprotected);
	ssh_string_free_char(unprotected);
	if (!container) {
		return std::nullopt;
	}
	auto plain = detail::plain_parts(*container);
	detail::wipe(*container);
	if (!plain) {
		return std::nullopt;
	}
	auto &section = plain->private_section;
	for (std::uint8_t pad = 1; section.size() % detail::AES_BLOCK != 0; ++pad) {
		section.push_back(pad);
	}
	std::uint8_t salt[detail::SALT];
	std::uint8_t derived[detail::AES_KEY + detail::AES_IV];
	const bool is_encrypted = randomness::fill({reinterpret_cast<char *>(salt), sizeof(salt)})
		&& bcrypt_pbkdf(passphrase.data(), passphrase.size(), salt, sizeof(salt), derived, sizeof(derived), rounds) == 0
		&& detail::encrypt_in_place(section, derived, derived + detail::AES_KEY);
	for (auto &byte : derived) {
		static_cast<volatile std::uint8_t &>(byte) = 0;
	}
	if (!is_encrypted) {
		detail::wipe(section);
		return std::nullopt;
	}
	detail::Bytes kdf_options;
	detail::add_string(kdf_options, salt, sizeof(salt));
	detail::add_number(kdf_options, rounds);
	detail::Bytes out(detail::MAGIC.begin(), detail::MAGIC.end());
	detail::add_string(out, "aes256-ctr"sv);
	detail::add_string(out, "bcrypt"sv);
	detail::add_string(out, kdf_options.data(), kdf_options.size());
	detail::add_number(out, 1);
	detail::add_string(out, plain->public_key.data(), plain->public_key.size());
	detail::add_string(out, section.data(), section.size());
	return detail::encoded(out);
}

} // namespace sudokey::openssh_key
