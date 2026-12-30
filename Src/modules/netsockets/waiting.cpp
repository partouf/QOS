// Waiting for several at once (see waiting.h)
#include "waiting.h"

#include "datagrams.h"
#include "tcp.h"

#include "qos/modules/netstack.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace netsockets::waiting::detail {

// netstack's side of thing (the same, with netstack's number); nothing if
// it isn't the caller's
std::optional<::sockets::WaitFor> behind(const ::sockets::WaitFor &thing)
{
	std::optional<std::uint32_t> number;
	switch (thing.kind) {
	case ::sockets::Kind::DATAGRAM:
		if (const auto binding = datagrams::binding_of(static_cast<Socket>(thing.handle))) {
			number = static_cast<std::uint32_t>(*binding);
		}
		break;
	case ::sockets::Kind::STREAM:
		if (const auto connection = tcp::connection_of(static_cast<Stream>(thing.handle))) {
			number = static_cast<std::uint32_t>(*connection);
		}
		break;
	case ::sockets::Kind::LISTENER:
		if (const auto listener = tcp::listener_of(static_cast<Listener>(thing.handle))) {
			number = static_cast<std::uint32_t>(*listener);
		}
		break;
	case ::sockets::Kind::EVENTS:
		break;	// fs's
	}
	if (!number) {
		return std::nullopt;
	}
	return ::sockets::WaitFor{thing.kind, *number, thing.events, 0};
}

} // namespace netsockets::waiting::detail

namespace netsockets::waiting {

std::uint32_t wait(const std::span<::sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = netsockets::waiting::detail;
	std::vector<::sockets::WaitFor> asked;
	std::vector<std::size_t> asker;	// asked[i] is things[asker[i]]
	std::uint32_t unknown = 0;	// not the caller's: ready, and no wait
	for (std::size_t i = 0; i < things.size(); ++i) {
		things[i].ready = 0;
		if (const auto found = detail::behind(things[i])) {
			asked.push_back(*found);
			asker.push_back(i);
		} else {
			things[i].ready = things[i].events;
			++unknown;
		}
	}
	const auto count = netstack::wait(asked, unknown != 0 ? 0 : timeout_ms);
	for (std::size_t i = 0; i < asked.size(); ++i) {
		things[asker[i]].ready = asked[i].ready;
	}
	return count + unknown;
}

} // namespace netsockets::waiting
