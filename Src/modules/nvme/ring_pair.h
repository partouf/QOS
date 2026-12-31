#pragma once
// A submission ring and its completion ring, used for one command at a time:
// put in, waited for by polling. Whoever calls holds the controller's lock.
#include "registers.h"

#include <cstdint>

namespace nvme {

enum class Outcome : std::uint8_t {
	DONE,
	REFUSED,	// the controller answered with an error
	NO_ANSWER,	// not in time, or it stopped: it has to be started again
};

class RingPair {
public:
	static constexpr std::uint32_t MOST_ENTRIES = 16;

	// Its memory (a page each), once; false if there is none
	bool allocate();
	// Empty, as after the controller started: entries of each ring; doorbells:
	// the submission ring's, the completion ring's is distance bytes further
	void start(std::uintptr_t registers, std::uintptr_t doorbells, std::uint32_t distance, std::uint32_t entries);

	std::uint64_t submissions_physical() const;
	std::uint64_t completions_physical() const;

	Outcome run(Command command, std::uint32_t timeout_ms);
	std::uint16_t last_status() const { return last_status_; }	// of a REFUSED one: type and code

private:
	Command *submissions_ = nullptr;
	volatile Completion *completions_ = nullptr;
	std::uintptr_t registers_ = 0;
	std::uintptr_t submission_doorbell_ = 0;
	std::uintptr_t completion_doorbell_ = 0;
	std::uint32_t entries_ = 0;
	std::uint32_t tail_ = 0;
	std::uint32_t head_ = 0;
	std::uint16_t phase_ = 1;	// what a new completion has
	std::uint16_t next_id_ = 0;
	std::uint16_t last_status_ = 0;
};

} // namespace nvme
