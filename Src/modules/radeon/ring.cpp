#include "ring.h"

namespace radeon {

void Ring::init(const std::uintptr_t address, const std::uint32_t words, const std::uint32_t filler)
{
	start_ = reinterpret_cast<volatile std::uint32_t *>(address);
	words_ = words;
	next_ = 0;
	filler_ = filler;
	for (std::uint32_t word = 0; word < words; ++word) {
		start_[word] = filler;
	}
}

void Ring::add(const std::span<const std::uint32_t> command)
{
	for (const auto word : command) {
		put(word);
	}
}

void Ring::pad(const std::uint32_t words)
{
	while ((next_ & (words - 1)) != 0) {
		put(filler_);
	}
}

void Ring::put(const std::uint32_t word)
{
	start_[next_] = word;
	next_ = (next_ + 1) & (words_ - 1);
}

} // namespace radeon
