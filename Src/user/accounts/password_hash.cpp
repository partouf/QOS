#include "password_hash.h"

#include "../../../third_party/monocypher/src/monocypher.h"

#include "qos/modules/randomness.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <vector>

namespace accounts::password_hash::detail {

// 19MB, twice over: OWASP's lowest advice for Argon2id
constexpr std::uint32_t BLOCKS = 19456;	// of 1KB
constexpr std::uint32_t PASSES = 2;
constexpr std::uint32_t LANES = 1;

constexpr std::string_view DIGITS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Without the '=' at the end, as this form has it
std::string base64(const std::span<const std::uint8_t> bytes)
{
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

// The bytes of a text base64() made; nothing for another character
std::optional<std::vector<std::uint8_t>> from_base64(const std::string_view text)
{
	std::vector<std::uint8_t> bytes;
	std::uint32_t bits = 0;
	int count = 0;
	for (const char c : text) {
		const auto digit = DIGITS.find(c);
		if (digit == std::string_view::npos) {
			return std::nullopt;
		}
		bits = bits << 6 | static_cast<std::uint32_t>(digit);
		count += 6;
		if (count >= 8) {
			count -= 8;
			bytes.push_back(static_cast<std::uint8_t>(bits >> count));
		}
	}
	return bytes;
}

using Hash = std::array<std::uint8_t, 32>;

struct Cost {
	std::uint32_t blocks;	// of 1KB
	std::uint32_t passes;
	std::uint32_t lanes;
};

// Nothing without memory
std::optional<Hash> hash_of(const std::string_view password, const std::span<const std::uint8_t> salt, const Cost &cost)
{
	const std::unique_ptr<void, decltype(&std::free)> work_area{std::malloc(std::size_t{cost.blocks} * 1024), &std::free};
	if (work_area == nullptr) {
		return std::nullopt;
	}
	const crypto_argon2_config config{.algorithm = CRYPTO_ARGON2_ID, .nb_blocks = cost.blocks, .nb_passes = cost.passes,
		.nb_lanes = cost.lanes};
	const crypto_argon2_inputs inputs{.pass = reinterpret_cast<const std::uint8_t *>(password.data()), .salt = salt.data(),
		.pass_size = static_cast<std::uint32_t>(password.size()), .salt_size = static_cast<std::uint32_t>(salt.size())};
	Hash hash{};
	crypto_argon2(hash.data(), hash.size(), work_area.get(), config, inputs, crypto_argon2_no_extras);
	return hash;
}

std::string cost_text(const Cost &cost)
{
	return "v=19$m=" + std::to_string(cost.blocks) + ",t=" + std::to_string(cost.passes) + ",p=" + std::to_string(cost.lanes);
}

constexpr Cost COST{BLOCKS, PASSES, LANES};

} // namespace accounts::password_hash::detail

namespace accounts::password_hash {

std::optional<std::string> make(const std::string_view password)
{
	std::array<std::uint8_t, 16> salt{};
	if (!randomness::fill(std::span<char>{reinterpret_cast<char *>(salt.data()), salt.size()})) {
		return std::nullopt;
	}
	const auto hash = detail::hash_of(password, salt, detail::COST);
	if (!hash) {
		return std::nullopt;
	}
	return std::string{START} + detail::cost_text(detail::COST) + '$' + detail::base64(salt) + '$' + detail::base64(*hash);
}

std::string_view nobodys()
{
	return "$argon2id$v=19$m=19456,t=2,p=1$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
}

bool fits(const std::string_view password, const std::string_view stored)
{
	// only what make() makes: no other cost to be talked into
	const auto start = std::string{START} + detail::cost_text(detail::COST) + '$';
	if (!stored.starts_with(start)) {
		return false;
	}
	const auto rest = stored.substr(start.size());
	const auto middle = rest.find('$');
	if (middle == std::string_view::npos) {
		return false;
	}
	const auto salt = detail::from_base64(rest.substr(0, middle));
	const auto expected = detail::from_base64(rest.substr(middle + 1));
	if (!salt || salt->size() < 8 || !expected || expected->size() != detail::Hash{}.size()) {
		return false;
	}
	const auto hash = detail::hash_of(password, *salt, detail::COST);
	return hash && crypto_verify32(hash->data(), expected->data()) == 0;
}

} // namespace accounts::password_hash
