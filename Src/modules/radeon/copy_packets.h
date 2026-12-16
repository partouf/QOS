#pragma once
// The copy engine's commands on this generation (Linux's evergreend.h):
// what it is in bits 28-31, how many words in bits 0-19. Addresses are 40
// bits, the low 32 first.

#include <array>
#include <cstdint>

namespace radeon::copy_packets {

constexpr std::uint32_t NOTHING = 0xF0000000;

// One word written to address (a multiple of 4)
constexpr std::array<std::uint32_t, 4> write_word(const std::uint64_t address, const std::uint32_t value)
{
	constexpr std::uint32_t WRITE = 0x20000000;
	constexpr std::uint32_t WORDS = 1;
	return {WRITE | WORDS, static_cast<std::uint32_t>(address) & ~3u, static_cast<std::uint32_t>(address >> 32) & 0xFF, value};
}

constexpr std::uint32_t MOST_WORDS = 0xFFFFF;	// in one fill or copy

// words words from address on become value
constexpr std::array<std::uint32_t, 4> fill(const std::uint64_t address, const std::uint32_t words, const std::uint32_t value)
{
	constexpr std::uint32_t FILL = 0xD0000000;
	constexpr std::uint32_t HIGH_SHIFT = 16;	// its high bits sit elsewhere than in the others
	return {FILL | words, static_cast<std::uint32_t>(address) & ~3u, value,
		(static_cast<std::uint32_t>(address >> 32) & 0xFF) << HIGH_SHIFT};
}

constexpr std::array<std::uint32_t, 5> copy(const std::uint64_t to, const std::uint64_t from, const std::uint32_t words)
{
	constexpr std::uint32_t COPY = 0x30000000;
	return {COPY | words, static_cast<std::uint32_t>(to) & ~3u, static_cast<std::uint32_t>(from) & ~3u,
		static_cast<std::uint32_t>(to >> 32) & 0xFF, static_cast<std::uint32_t>(from >> 32) & 0xFF};
}

// number written to address once everything before it is done and in memory
constexpr std::array<std::uint32_t, 4> fence(const std::uint64_t address, const std::uint32_t number)
{
	constexpr std::uint32_t FENCE = 0x60000000;
	return {FENCE, static_cast<std::uint32_t>(address) & ~3u, static_cast<std::uint32_t>(address >> 32) & 0xFF, number};
}

static_assert(fill(0xF0FF11000, 16, 7) == std::array<std::uint32_t, 4>{0xD0000010, 0x0FF11000, 7, 0x000F0000});
static_assert(copy(0xF0FF11000, 0xF00001000, 16) == std::array<std::uint32_t, 5>{0x30000010, 0x0FF11000, 0x00001000, 0xF, 0xF});
static_assert(write_word(0xF0FF11000, 0xDEADBEEF) == std::array<std::uint32_t, 4>{0x20000001, 0x0FF11000, 0xF, 0xDEADBEEF});

} // namespace radeon::copy_packets
