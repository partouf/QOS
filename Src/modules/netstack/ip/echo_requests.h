#pragma once

// The pings this host sent and which of them were answered. Only the last
// ones are kept, so nothing has to be cleaned up when a program ends while it
// waits.

#include "ip/ipv4.h"
#include "qos/spinlock.h"

#include <array>
#include <cstdint>

namespace netstack {

class EchoRequests {
public:
	// The sequence number for a new ping to destination
	std::uint16_t add(ipv4::Address destination);

	// An answer came from source (nothing if it wasn't asked)
	void note_answer(ipv4::Address source, std::uint16_t sequence);

	[[nodiscard]] bool is_answered(std::uint16_t sequence);

private:
	struct Request {
		ipv4::Address destination;
		std::uint16_t sequence = 0;
		bool is_used = false;
		bool is_answered = false;
	};
	static constexpr std::uint32_t KEPT = 64;

	Request &slot_of(const std::uint16_t sequence) { return requests_[sequence % KEPT]; }

	qos::SpinLock lock_;
	std::uint16_t last_sequence_ = 0;
	std::array<Request, KEPT> requests_{};
};

} // namespace netstack
