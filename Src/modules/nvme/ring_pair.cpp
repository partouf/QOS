// A pair of rings (ring_pair.h)
#include "ring_pair.h"

#include "transfer.h"

#include "qos/memory.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"

#include <atomic>

namespace nvme::ring_pair::detail {

void write_register(const std::uintptr_t address, const std::uint32_t value)
{
	*reinterpret_cast<volatile std::uint32_t *>(address) = value;
}

} // namespace nvme::ring_pair::detail

namespace nvme {

bool RingPair::allocate()
{
	if (submissions_ == nullptr) {
		submissions_ = reinterpret_cast<Command *>(memory::allocate_dma(transfer::PAGE));
	}
	if (completions_ == nullptr) {
		completions_ = reinterpret_cast<volatile Completion *>(memory::allocate_dma(transfer::PAGE));
	}
	return submissions_ != nullptr && completions_ != nullptr;
}

void RingPair::start(const std::uintptr_t registers, const std::uintptr_t doorbells, const std::uint32_t distance,
	const std::uint32_t entries)
{
	registers_ = registers;
	submission_doorbell_ = doorbells;
	completion_doorbell_ = doorbells + distance;
	entries_ = entries;
	tail_ = 0;
	head_ = 0;
	phase_ = 1;
	memset(submissions_, 0, transfer::PAGE);
	memset(const_cast<Completion *>(completions_), 0, transfer::PAGE);
}

std::uint64_t RingPair::submissions_physical() const
{
	return memory::physical(reinterpret_cast<std::uintptr_t>(submissions_));
}

std::uint64_t RingPair::completions_physical() const
{
	return memory::physical(reinterpret_cast<std::uintptr_t>(completions_));
}

Outcome RingPair::run(Command command, const std::uint32_t timeout_ms)
{
	command.id = next_id_++;
	submissions_[tail_] = command;
	tail_ = (tail_ + 1) % entries_;
	std::atomic_signal_fence(std::memory_order_seq_cst);	// the command is in memory before the doorbell (x86 keeps the order)
	ring_pair::detail::write_register(submission_doorbell_, tail_);

	const auto &completion = completions_[head_];
	const auto start = uptime::milliseconds();
	while ((completion.status & 1) != phase_) {
		const auto state = *reinterpret_cast<volatile const std::uint32_t *>(registers_ + CSTS);
		if ((state & CSTS_FATAL) != 0 || uptime::milliseconds() - start >= timeout_ms) {	// all ones: it is gone
			return Outcome::NO_ANSWER;
		}
		__builtin_ia32_pause();
	}
	std::atomic_signal_fence(std::memory_order_seq_cst);
	const bool is_ours = completion.id == command.id;
	last_status_ = static_cast<std::uint16_t>(completion.status >> 1);
	head_ = (head_ + 1) % entries_;
	if (head_ == 0) {
		phase_ ^= 1;
	}
	ring_pair::detail::write_register(completion_doorbell_, head_);
	if (!is_ours) {
		return Outcome::NO_ANSWER;
	}
	return last_status_ == 0 ? Outcome::DONE : Outcome::REFUSED;
}

} // namespace nvme
