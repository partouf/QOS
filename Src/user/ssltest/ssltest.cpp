// ssltest: OpenSSL (the port openssl, lib/libcrypto.so) on QOS: its
// random numbers, which it seeds itself (Docs/Random.md: getentropy if the
// program links it, else /dev/urandom; this program doesn't call
// getentropy, so libcrypto's weak reference to it stays unresolved and
// OpenSSL reads /dev/urandom), and a known SHA-256. Prints a line per
// check and exits with the number that failed.
#include "qos/runtime/print.h"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <string>
#include <string_view>

namespace ssltest::detail {

using namespace std::literals;

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
		char reason[256];
		ERR_error_string_n(ERR_get_error(), reason, sizeof reason);
		qos::runtime::println("  openssl: {}", reason);
	}
}

std::string hex_of(const unsigned char *bytes, const std::size_t count)
{
	constexpr char DIGITS[] = "0123456789abcdef";
	std::string text;
	for (std::size_t i = 0; i < count; ++i) {
		text += DIGITS[bytes[i] >> 4];
		text += DIGITS[bytes[i] & 0xF];
	}
	return text;
}

} // namespace ssltest::detail

int main()
{
	namespace detail = ssltest::detail;
	std::array<unsigned char, 32> first{};
	std::array<unsigned char, 32> second{};
	detail::check("RAND_bytes (OpenSSL seeds itself)", RAND_bytes(first.data(), first.size()) == 1
		&& RAND_bytes(second.data(), second.size()) == 1);
	detail::check("two RAND_bytes differ", first != second);
	detail::check("RAND_status: seeded", RAND_status() == 1);
	qos::runtime::println("  {}", detail::hex_of(first.data(), first.size()));

	unsigned char digest[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	detail::check("SHA-256 of \"abc\"", EVP_Digest("abc", 3, digest, &length, EVP_sha256(), nullptr) == 1
		&& detail::hex_of(digest, length) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

	qos::runtime::println("ssltest: {} failed", detail::failures);
	return detail::failures;
}
