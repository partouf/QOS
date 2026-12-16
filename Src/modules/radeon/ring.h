#pragma once
// Commands for an engine of a GPU: words one after the other in a ring in
// memory that both see. The processor adds at the write pointer and then
// tells the engine how far it got; the engine follows with its read pointer.
// How it is told, and what the words mean, is the engine's.

#include <cstdint>
#include <span>

namespace radeon {

// No member initialisers: zero, in .bss
class Ring {
public:
	// An empty one of words (a power of two) at address; filler: a word the
	// engine skips
	void init(std::uintptr_t address, std::uint32_t words, std::uint32_t filler);

	// One command. The caller has seen to it that there is room.
	void add(std::span<const std::uint32_t> command);

	// Filled up to a multiple of words (a power of two), for engines that
	// fetch that many at a time
	void pad(std::uint32_t words);

	// Where the next word goes, in words from the start
	std::uint32_t write_position() const { return next_; }
	std::uint32_t words() const { return words_; }

private:
	void put(std::uint32_t word);

	volatile std::uint32_t *start_;
	std::uint32_t words_;
	std::uint32_t next_;
	std::uint32_t filler_;
};

} // namespace radeon
