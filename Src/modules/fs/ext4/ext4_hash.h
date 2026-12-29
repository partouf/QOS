#pragma once
// The hash of a name in a hashed directory (ext4_hash.cpp)
#include <array>
#include <cstdint>
#include <string_view>

namespace fs::ext4 {

// HashRoot::hash_version
enum class HashVersion : std::uint8_t {
	LEGACY = 0,
	HALF_MD4 = 1,
	TEA = 2,
};
constexpr std::uint8_t MOST_HASH_VERSION = 2;

// Its lowest bit is 0. is_unsigned: how the machine that made the volume
// sees a byte over 127; seed: all zeros for the algorithm's own.
std::uint32_t hash_of(std::string_view name, HashVersion version, bool is_unsigned, const std::array<std::uint32_t, 4> &seed);

} // namespace fs::ext4
