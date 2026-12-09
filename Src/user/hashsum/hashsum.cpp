// hashsum ALGORITHM [FILE...]: a checksum of each file, or of the standard
// input without files, as Linux's sha256sum and friends print it: the
// digest in lowercase hex, two spaces, the name ("-" for the standard
// input). ALGORITHM is any digest OpenSSL's libcrypto knows by name: md5,
// sha1, sha256, sha512, sha3-256, blake2b512, ... Files are read in
// pieces, so their size doesn't matter. Exits with 0, 1 if a file can't be
// read (the others are still summed), 2 for an unknown algorithm or no
// arguments.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <openssl/evp.h>

#include <stdio.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace hashsum::detail {

using namespace std::literals;

constexpr int CANT_READ = 1;
constexpr int BAD_ARGUMENTS = 2;
constexpr std::size_t PIECE = 4096;	// bytes read at a time

struct ContextFree {
	void operator()(EVP_MD_CTX *context) const { EVP_MD_CTX_free(context); }
};
using Context = std::unique_ptr<EVP_MD_CTX, ContextFree>;

struct FileClose {
	void operator()(FILE *file) const { fclose(file); }
};
using File = std::unique_ptr<FILE, FileClose>;

// The digest of everything file gives, in lowercase hex; empty if reading
// or hashing failed
std::string digest_of(FILE *file, const EVP_MD *algorithm)
{
	const Context context{EVP_MD_CTX_new()};
	if (!context || EVP_DigestInit_ex(context.get(), algorithm, nullptr) != 1) {
		return {};
	}
	unsigned char piece[PIECE];
	for (;;) {
		const auto count = fread(piece, 1, sizeof(piece), file);
		if (count > 0 && EVP_DigestUpdate(context.get(), piece, count) != 1) {
			return {};
		}
		if (count < sizeof(piece)) {
			if (ferror(file) != 0) {
				return {};
			}
			break;
		}
	}
	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	if (EVP_DigestFinal_ex(context.get(), digest, &length) != 1) {
		return {};
	}
	constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
	std::string text;
	for (unsigned int i = 0; i < length; ++i) {
		text += HEX_DIGITS[digest[i] >> 4];
		text += HEX_DIGITS[digest[i] & 0xF];
	}
	return text;
}

// One line for name; false if it couldn't be read
bool sum(const std::string_view name, FILE *file, const EVP_MD *algorithm)
{
	const auto digest = file != nullptr ? digest_of(file, algorithm) : std::string{};
	if (digest.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "hashsum: {}: can't be read", name);
		return false;
	}
	qos::runtime::println("{}  {}", digest, name);
	return true;
}

} // namespace hashsum::detail

int main()
{
	namespace detail = hashsum::detail;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: hashsum ALGORITHM [FILE...] (md5, sha1, sha256, sha512, sha3-256, ...)");
		return detail::BAD_ARGUMENTS;
	}
	const std::string algorithm_name{arguments[0]};
	const EVP_MD *algorithm = EVP_get_digestbyname(algorithm_name.c_str());
	if (algorithm == nullptr) {
		qos::runtime::println(qos::runtime::stream::err(), "hashsum: no algorithm {}", algorithm_name);
		return detail::BAD_ARGUMENTS;
	}
	if (arguments.size() == 1) {
		return detail::sum(std::string_view{"-"}, stdin, algorithm) ? 0 : detail::CANT_READ;
	}
	int result = 0;
	for (std::size_t i = 1; i < arguments.size(); ++i) {
		const std::string path{arguments[i]};
		const detail::File file{fopen(path.c_str(), "rb")};
		if (!detail::sum(arguments[i], file.get(), algorithm)) {
			result = detail::CANT_READ;
		}
	}
	return result;
}
