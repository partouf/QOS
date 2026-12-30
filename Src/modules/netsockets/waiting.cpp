// Waiting for several at once (see waiting.h)
#include "waiting.h"

#include "datagrams.h"
#include "tcp.h"

#include "qos/modules/channels.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/netstack.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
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
	default:
		break;	// other modules' (Mixed)
	}
	if (!number) {
		return std::nullopt;
	}
	return ::sockets::WaitFor{thing.kind, *number, thing.events, 0};
}

bool is_of_other_module(const ::sockets::WaitFor &thing)
{
	return thing.kind == ::sockets::Kind::EVENTS || thing.kind == ::sockets::Kind::LOCAL_STREAM
		|| thing.kind == ::sockets::Kind::LOCAL_LISTENER || thing.kind == ::sockets::Kind::REMOTE_TERMINAL;
}

// Things of several modules: each module looks at its own, and wakes the
// calling flow when one of them changes
class Mixed {
public:
	explicit Mixed(const std::span<::sockets::WaitFor> things) : things_{things}
	{
		for (std::size_t i = 0; i < things.size(); ++i) {
			auto thing = things[i];
			thing.ready = 0;
			switch (thing.kind) {
			case ::sockets::Kind::REMOTE_TERMINAL:
				terminals_.push_back(i);
				break;
			case ::sockets::Kind::EVENTS:
				has_events_ = true;
				local_.add(thing, i);
				break;
			case ::sockets::Kind::LOCAL_STREAM:
				thing.kind = ::sockets::Kind::STREAM;
				local_.add(thing, i);
				break;
			case ::sockets::Kind::LOCAL_LISTENER:
				thing.kind = ::sockets::Kind::LISTENER;
				local_.add(thing, i);
				break;
			default:
				if (const auto found = behind(thing)) {
					network_.add(*found, i);
				} else {
					unknown_.push_back(i);
				}
			}
		}
	}

	// Each thing's ready set; how many have any
	std::uint32_t look()
	{
		std::uint32_t count = 0;
		static_cast<void>(netstack::wait(std::span{network_.things}, 0));
		static_cast<void>(fs::wait_sockets(std::span{local_.things}, 0));
		for (const auto *part : {&network_, &local_}) {
			for (std::size_t i = 0; i < part->things.size(); ++i) {
				count += set_ready(part->asker[i], part->things[i].ready);
			}
		}
		for (const auto i : terminals_) {
			count += set_ready(i, terminal_ready(i));
		}
		for (const auto i : unknown_) {
			count += set_ready(i, things_[i].events);
		}
		return count;
	}

	// Until one of them may have changed, at most milliseconds
	void wait(const std::uint32_t start, const std::uint32_t milliseconds) const
	{
		constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
		constexpr std::uint32_t REST = 1000;	// microseconds
		if (!(has_events_ ? events::prepare_wait(events::caller_mailbox()) : threads::prepare_wake())) {
			uptime::nap(REST);	// no flow to block: the program is being ended, or no room
			return;
		}
		if (watch()) {
			const auto limit = milliseconds == ::sockets::NO_TIME_LIMIT ? 0 : std::min(milliseconds, LONGEST_MS) * 1000;	// 0: none
			const auto rest = network_.things.empty() ? 0 : netstack::longest_rest(start);
			static_cast<void>(threads::wait_for_wake(rest != 0 && (limit == 0 || rest < limit) ? rest : limit));
		} else {
			threads::cancel_wake();
		}
		netstack::unwatch();
		fs::unwatch_sockets();
		channels::unwatch_remote();
	}

private:
	struct Part {
		std::vector<::sockets::WaitFor> things;
		std::vector<std::size_t> asker;	// things[i] is the caller's asker[i]

		void add(const ::sockets::WaitFor &thing, const std::size_t i)
		{
			things.push_back(thing);
			asker.push_back(i);
		}
		std::span<const char> bytes() const
		{
			return {reinterpret_cast<const char *>(things.data()), things.size() * sizeof(::sockets::WaitFor)};
		}
	};

	std::uint32_t set_ready(const std::size_t i, const std::uint32_t ready)
	{
		things_[i].ready = ready;
		return ready != 0 ? 1 : 0;
	}

	std::uint32_t terminal_ready(const std::size_t i) const
	{
		return channels::remote_ready(static_cast<channels::Terminal>(things_[i].handle)) & things_[i].events;
	}

	// The flow recorded everywhere, with nothing ready meanwhile
	bool watch() const
	{
		return netstack::watch(network_.bytes()) == 0 && fs::watch_sockets(local_.bytes()) == 0
			&& std::ranges::all_of(terminals_, [&](const std::size_t i) {
				return channels::watch_remote(static_cast<channels::Terminal>(things_[i].handle)) && terminal_ready(i) == 0;
			});
	}

	std::span<::sockets::WaitFor> things_;	// the caller's
	Part network_;
	Part local_;	// and the events: fs looks at both
	std::vector<std::size_t> terminals_;
	std::vector<std::size_t> unknown_;	// not the caller's: ready
	bool has_events_ = false;
};

std::uint32_t wait_mixed(const std::span<::sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	Mixed mixed{things};
	const auto start = uptime::milliseconds();
	for (;;) {
		const auto count = mixed.look();
		const auto waited = uptime::milliseconds() - start;
		if (count != 0 || (timeout_ms != ::sockets::NO_TIME_LIMIT && waited >= timeout_ms)) {
			return count;
		}
		mixed.wait(start, timeout_ms == ::sockets::NO_TIME_LIMIT ? timeout_ms : timeout_ms - waited);
	}
}

} // namespace netsockets::waiting::detail

namespace netsockets::waiting {

std::uint32_t wait(const std::span<::sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = netsockets::waiting::detail;
	if (std::ranges::any_of(things, detail::is_of_other_module)) {
		return detail::wait_mixed(things, timeout_ms);
	}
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
