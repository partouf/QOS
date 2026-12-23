// SHA-256 through libcrypto (see sha256.h)
#include "bindist/sha256.h"

#include <openssl/evp.h>

namespace bindist {

struct Sha256::Context {
	EVP_MD_CTX *digest = EVP_MD_CTX_new();
	~Context() { EVP_MD_CTX_free(digest); }
};

Sha256::Sha256()
	: context_{std::make_unique<Context>()}
{
	is_good_ = context_->digest != nullptr && EVP_DigestInit_ex(context_->digest, EVP_sha256(), nullptr) == 1;
}

Sha256::~Sha256() = default;

bool Sha256::add(const std::span<const std::byte> bytes)
{
	if (is_good_ && !bytes.empty()) {
		is_good_ = EVP_DigestUpdate(context_->digest, bytes.data(), bytes.size()) == 1;
	}
	return is_good_;
}

bool Sha256::add(const std::string_view bytes)
{
	return add(std::as_bytes(std::span{bytes.data(), bytes.size()}));
}

std::string Sha256::finish()
{
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	if (!is_good_ || EVP_DigestFinal_ex(context_->digest, digest, &length) != 1) {
		is_good_ = false;
		return {};
	}
	is_good_ = false;
	constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
	std::string hex;
	hex.reserve(2 * length);
	for (unsigned int i = 0; i < length; ++i) {
		hex += HEX_DIGITS[digest[i] >> 4];
		hex += HEX_DIGITS[digest[i] & 0xF];
	}
	return hex;
}

std::string sha256_hex(const std::string_view bytes)
{
	Sha256 digest;
	digest.add(bytes);
	return digest.finish();
}

} // namespace bindist
