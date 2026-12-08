// Monocypher (third_party/monocypher) against the RFCs' test vectors, for
// the random number generator (Docs/Random.md): ChaCha20 as RFC 8439
// section 2.4.2 encrypts its sample text, BLAKE2b-512 of "abc" as RFC 7693
// appendix A gives it, and crypto_wipe clearing a key.
#include "../../third_party/monocypher/src/monocypher.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vector>

namespace monocypher_test::detail {

int checks = 0;
int failures = 0;

void check(const char *name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name);
	}
}

std::vector<std::uint8_t> bytes_of(const std::string_view hex)
{
	std::vector<std::uint8_t> bytes;
	for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
		const auto digit = [](const char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
		bytes.push_back(static_cast<std::uint8_t>(digit(hex[i]) << 4 | digit(hex[i + 1])));
	}
	return bytes;
}

void chacha20_rfc8439()
{
	std::array<std::uint8_t, 32> key{};
	for (std::size_t i = 0; i < key.size(); ++i) {
		key[i] = static_cast<std::uint8_t>(i);
	}
	const auto nonce = bytes_of("000000000000004a00000000");
	constexpr std::string_view text = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip "
		"for the future, sunscreen would be it.";
	const auto expected = bytes_of(
		"6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b"
		"f91b65c5524733ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d8"
		"07ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736"
		"5af90bbf74a35be6b40b8eedf2785e42874d");
	std::vector<std::uint8_t> cipher(text.size());
	const auto counter = crypto_chacha20_ietf(cipher.data(), reinterpret_cast<const std::uint8_t *>(text.data()),
		text.size(), key.data(), nonce.data(), 1);
	check("ChaCha20, RFC 8439 2.4.2: the ciphertext", cipher == expected);
	check("ChaCha20: the next block counter", counter == 3);
	std::vector<std::uint8_t> stream(64);
	crypto_chacha20_ietf(stream.data(), nullptr, stream.size(), key.data(), nonce.data(), 1);
	std::vector<std::uint8_t> first_block(text.begin(), text.begin() + 64);
	for (std::size_t i = 0; i < 64; ++i) {
		first_block[i] ^= stream[i];
	}
	check("ChaCha20: keystream xor text = ciphertext", std::equal(first_block.begin(), first_block.end(), expected.begin()));
}

void blake2b_rfc7693()
{
	const auto expected = bytes_of(
		"ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
		"7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
	std::array<std::uint8_t, 64> hash{};
	const std::uint8_t abc[] = {'a', 'b', 'c'};
	crypto_blake2b(hash.data(), hash.size(), abc, sizeof abc);
	check("BLAKE2b-512, RFC 7693 appendix A: \"abc\"", std::vector<std::uint8_t>(hash.begin(), hash.end()) == expected);
}

void wipe()
{
	std::array<std::uint8_t, 32> key{};
	key.fill(0xA5);
	crypto_wipe(key.data(), key.size());
	check("crypto_wipe clears", key == std::array<std::uint8_t, 32>{});
}

} // namespace monocypher_test::detail

int main()
{
	namespace detail = monocypher_test::detail;
	detail::chacha20_rfc8439();
	detail::blake2b_rfc7693();
	detail::wipe();
	std::printf("monocypher: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
