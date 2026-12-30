// MD5 through libcrypto (see md5.h)
#include "md5.h"

#include "qos/modules/fs.h"

#include <openssl/evp.h>

#include <vector>

namespace pkg::ubuntu {

struct Md5::Context {
	EVP_MD_CTX *digest = EVP_MD_CTX_new();
	bool is_good = EVP_DigestInit_ex(digest, EVP_md5(), nullptr) == 1;
	~Context() { EVP_MD_CTX_free(digest); }
};

Md5::Md5()
	: context_{std::make_unique<Context>()}
{
}

Md5::~Md5() = default;

void Md5::add(const std::span<const std::byte> bytes)
{
	context_->is_good = context_->is_good && EVP_DigestUpdate(context_->digest, bytes.data(), bytes.size()) == 1;
}

std::string Md5::finish()
{
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	if (!context_->is_good || EVP_DigestFinal_ex(context_->digest, digest, &length) != 1) {
		return {};
	}
	constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
	std::string hex;
	for (unsigned int i = 0; i < length; ++i) {
		hex += HEX_DIGITS[digest[i] >> 4];
		hex += HEX_DIGITS[digest[i] & 0xF];
	}
	return hex;
}

std::string md5_of_file(const std::string_view path)
{
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return {};
	}
	Md5 digest;
	std::vector<char> piece(256 * 1024);
	for (std::uint64_t offset = 0; offset < size;) {
		const auto got = fs::read(path, offset, piece);
		if (got == 0 || got == fs::FAILED) {
			return {};
		}
		digest.add(std::as_bytes(std::span{piece}.first(got)));
		offset += got;
	}
	return digest.finish();
}

} // namespace pkg::ubuntu
