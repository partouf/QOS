#pragma once
// The card's copy engine: it fills and copies the card's memory without any
// firmware. Off until the first Session starts it, then on: without commands
// it is idle.
#include "cards.h"

#include <cstdint>

#include "qos/spinlock.h"

namespace radeon::copy_engine {

// The engine, for one user at a time. Addresses are the GPU's.
//
//   Session session{card};
//   if (session.result() == Result::DONE) {
//       session.fill(address, words, 0);
//       session.copy(other, address, words);
//       if (session.finish()) { ... both are done ... }
//   }
class Session {
public:
	// Starts it if it is off: result() DONE, or why not (NOT_MAPPED, BUSY)
	explicit Session(const cards::Found &card);
	~Session() = default;
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	Result result() const { return result_; }

	// Commands, in order; at most MOST_COMMANDS before a finish. Addresses
	// are multiples of 4, the places of one copy don't overlap.
	void write_word(std::uint64_t address, std::uint32_t value);
	void fill(std::uint64_t address, std::uint32_t words, std::uint32_t value);
	void copy(std::uint64_t to, std::uint64_t from, std::uint32_t words);

	// Hand them over and wait (a limited time) until all are done and what
	// they wrote is there for the processor too. False: the engine doesn't
	// answer, and was switched off; nothing more can be asked of this Session
	bool finish();

private:
	const qos::SpinLock::Hold hold_;
	const cards::Found &card_;
	Result result_;
};

constexpr std::uint32_t MOST_COMMANDS = 800;	// (a fill or copy of more than 4MB counts for each 4MB)

// Its registers now (changes nothing)
Engine state(const cards::Found &card);

} // namespace radeon::copy_engine
