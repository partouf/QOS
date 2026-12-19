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

// netstack's side of thing; nothing if it isn't the caller's
std::optional<netstack::WaitFor> behind(const WaitFor &thing)
{
	const auto events = (thing.events & WAIT_READABLE ? netstack::WAIT_READABLE : 0)
		| (thing.events & WAIT_WRITABLE ? netstack::WAIT_WRITABLE : 0);
	switch (thing.kind) {
	case WaitKind::SOCKET:
		if (const auto binding = datagrams::binding_of(static_cast<Socket>(thing.handle))) {
			return netstack::WaitFor{netstack::WaitKind::BINDING, static_cast<std::uint32_t>(*binding), events, 0};
		}
		break;
	case WaitKind::STREAM:
		if (const auto connection = tcp::connection_of(static_cast<Stream>(thing.handle))) {
			return netstack::WaitFor{netstack::WaitKind::CONNECTION, static_cast<std::uint32_t>(*connection), events, 0};
		}
		break;
	case WaitKind::LISTENER:
		if (const auto listener = tcp::listener_of(static_cast<Listener>(thing.handle))) {
			return netstack::WaitFor{netstack::WaitKind::LISTENER, static_cast<std::uint32_t>(*listener), events, 0};
		}
		break;
	}
	return std::nullopt;
}

std::uint32_t ready_of(const netstack::WaitFor &thing)
{
	return (thing.ready & netstack::WAIT_READABLE ? WAIT_READABLE : 0) | (thing.ready & netstack::WAIT_WRITABLE ? WAIT_WRITABLE : 0);
}

} // namespace netsockets::waiting::detail

namespace netsockets::waiting {

std::uint32_t wait(const std::span<WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = netsockets::waiting::detail;
	std::vector<netstack::WaitFor> asked;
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
		things[asker[i]].ready = detail::ready_of(asked[i]);
	}
	return count + unknown;
}

} // namespace netsockets::waiting
