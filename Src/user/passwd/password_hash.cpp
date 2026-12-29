#include "password_hash.h"

#include "../../../third_party/monocypher/src/monocypher.h"

#include "qos/modules/randomness.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>

namespace passwd::password_hash::detail {

// 19MB, twice over: OWASP's lowest advice for Argon2id
constexpr std::uint32_t BLOCKS = 19456;	// of 1KB
constexpr std::uint32_t PASSES = 2;
constexpr std::uint32_t LANES = 1;

// Without the '=' at the end, as this form has it
std::string base64(const std::span<const std::uint8_t> bytes)
{
	constexpr std::string_view DIGITS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string text;
	std::uint32_t bits = 0;
	int count = 0;
	for (const auto byte : bytes) {
		bits = bits << 8 | byte;
		count += 8;
		while (count >= 6) {
			count -= 6;
			text += DIGITS[bits >> count & 0x3F];
		}
	}
	if (count != 0) {
		text += DIGITS[bits << (6 - count) & 0x3F];
	}
	return text;
}

} // namespace passwd::password_hash::detail

namespace passwd::password_hash {

std::optional<std::string> make(const std::string_view password)
{
	std::array<std::uint8_t, 16> salt{};
	if (!randomness::fill(std::span<char>{reinterpret_cast<char *>(salt.data()), salt.size()})) {
		return std::nullopt;
	}
	const std::unique_ptr<void, decltype(&std::free)> work_area{std::malloc(std::size_t{detail::BLOCKS} * 1024), &std::free};
	if (work_area == nullptr) {
		return std::nullopt;
	}
	const crypto_argon2_config config{.algorithm = CRYPTO_ARGON2_ID, .nb_blocks = detail::BLOCKS, .nb_passes = detail::PASSES,
		.nb_lanes = detail::LANES};
	const crypto_argon2_inputs inputs{.pass = reinterpret_cast<const std::uint8_t *>(password.data()), .salt = salt.data(),
		.pass_size = static_cast<std::uint32_t>(password.size()), .salt_size = static_cast<std::uint32_t>(salt.size())};
	std::array<std::uint8_t, 32> hash{};
	crypto_argon2(hash.data(), hash.size(), work_area.get(), config, inputs, crypto_argon2_no_extras);
	return std::string{START} + "v=19$m=" + std::to_string(detail::BLOCKS) + ",t=" + std::to_string(detail::PASSES) + ",p="
		+ std::to_string(detail::LANES) + '$' + detail::base64(salt) + '$' + detail::base64(hash);
}

} // namespace passwd::password_hash
