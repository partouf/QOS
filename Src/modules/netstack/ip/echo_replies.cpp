// The answers to pings (see echo_replies.h)
#include "ip/echo_replies.h"
#include "link/ethernet.h"
#include "ip/icmp.h"
#include "link/link.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack {

void EchoReplies::add(Interface &interface, const qos::net::MacAddress &source, const ipv4::Packet &packet)
{
	const auto size = ethernet::HEADER_SIZE + ipv4::HEADER_SIZE + packet.payload.size();
	const qos::SpinLock::Hold hold{lock_};
	if (count_ == MOST || size > qos::net::MAX_FRAME) {
		return;
	}
	auto &reply = replies_[count_];
	const auto bytes = std::span{reply.frame}.first(size).subspan(ethernet::HEADER_SIZE);
	if (!icmp::write_echo_reply(bytes.subspan(ipv4::HEADER_SIZE), packet.payload)
		|| !ipv4::write_header(bytes, {.source = packet.destination, .destination = packet.source,
			.protocol = ipv4::Protocol::ICMP})) {
		return;
	}
	reply.interface = &interface;
	reply.destination = source;
	reply.size = static_cast<std::uint32_t>(size);
	++count_;
}

bool EchoReplies::take_last(Reply &reply)
{
	const qos::SpinLock::Hold hold{lock_};
	if (count_ == 0) {
		return false;
	}
	reply = replies_[--count_];
	return true;
}

void EchoReplies::flush()
{
	if (__atomic_load_n(&count_, __ATOMIC_ACQUIRE) == 0) {	// nearly always, without the lock
		return;
	}
	Reply reply;
	while (take_last(reply)) {	// sent without the lock
		static_cast<void>(link::send_ipv4_to(*reply.interface, std::span{reply.frame}.first(reply.size), reply.destination));
	}
}

} // namespace netstack
