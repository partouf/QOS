#include "ip/echo_requests.h"

namespace netstack {

std::uint16_t EchoRequests::add(const ipv4::Address destination)
{
	const qos::SpinLock::Hold hold{lock_};
	const auto sequence = ++last_sequence_;
	slot_of(sequence) = {.destination = destination, .sequence = sequence, .is_used = true, .is_answered = false};
	return sequence;
}

void EchoRequests::note_answer(const ipv4::Address source, const std::uint16_t sequence)
{
	const qos::SpinLock::Hold hold{lock_};
	auto &request = slot_of(sequence);
	if (request.is_used && request.sequence == sequence && request.destination == source) {
		request.is_answered = true;
	}
}

bool EchoRequests::is_answered(const std::uint16_t sequence)
{
	const qos::SpinLock::Hold hold{lock_};
	const auto &request = slot_of(sequence);
	return request.is_used && request.sequence == sequence && request.is_answered;
}

} // namespace netstack
