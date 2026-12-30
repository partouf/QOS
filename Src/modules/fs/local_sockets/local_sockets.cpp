// Local sockets (see local_sockets.h); their table, passing things and
// readiness are in detail/
#include "local_sockets/local_sockets.h"
#include "local_sockets/detail/passing.h"
#include "local_sockets/detail/readiness.h"
#include "local_sockets/detail/socket_table.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::local_sockets {

void forget(const std::uint32_t program)
{
	fs::local_sockets::detail::forget(program);
}

std::uint32_t listen(const std::uint32_t program, const std::string_view name, ::sockets::Listener &listener)
{
	namespace detail = fs::local_sockets::detail;
	if (name.empty()) {
		return static_cast<std::uint32_t>(SocketError::BAD_NAME) + 1;
	}
	std::string own_name{name};	// outside the lock; the entry's old name comes back in it
	auto *fresh = new (std::nothrow) detail::ListenerEntry{};
	if (fresh == nullptr) {
		return static_cast<std::uint32_t>(SocketError::NO_MEMORY) + 1;
	}
	std::uint32_t result = 0;
	for (;;) {
		detail::make_room(detail::listeners, 1);
		detail::make_room(detail::holds, 1);
		const qos::SpinLock::Hold hold{detail::lock};
		if (std::ranges::any_of(detail::listeners, [&](const detail::ListenerEntry *const entry) {
			return entry->is_used && entry->name == name;
		})) {
			result = static_cast<std::uint32_t>(SocketError::NAME_TAKEN) + 1;
			break;
		}
		const auto free = std::ranges::find_if(detail::listeners, [](const detail::ListenerEntry *const entry) {
			return !entry->is_used;
		});
		if (!detail::has_room(detail::holds, 1) || (free == detail::listeners.end() && !detail::has_room(detail::listeners, 1))) {
			continue;	// taken meanwhile
		}
		auto *const entry = free != detail::listeners.end() ? *free : fresh;
		if (entry == fresh) {
			detail::listeners.push_back(fresh);
			fresh = nullptr;
		}
		const auto index = static_cast<std::uint32_t>(std::ranges::find(detail::listeners, entry) - detail::listeners.begin());
		entry->is_used = true;
		entry->holders = 1;
		entry->name.swap(own_name);
		const auto number = detail::listener_number(index, entry->generation);
		detail::holds.push_back({program, detail::What::LISTENER, number, 1});
		listener = static_cast<::sockets::Listener>(number);
		break;
	}
	delete fresh;
	return result;
}

std::uint32_t open(const std::uint32_t program, const std::string_view name, ::sockets::Stream &stream)
{
	namespace detail = fs::local_sockets::detail;
	const auto clearance = programs::clearance(program);
	detail::Connection *fresh = nullptr;	// made only when no entry is free
	std::uint32_t result = 0;
	for (;;) {
		detail::make_room(detail::connections, 1);
		detail::make_room(detail::holds, 1);
		bool is_fresh_needed = false;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			const auto listener = std::ranges::find_if(detail::listeners, [&](const detail::ListenerEntry *const entry) {
				return entry->is_used && entry->name == name;
			});
			if (listener == detail::listeners.end()) {
				result = static_cast<std::uint32_t>(SocketError::NO_LISTENER) + 1;
				break;
			}
			const auto free = std::ranges::find_if(detail::connections, [](const detail::Connection *const entry) {
				return !entry->is_used;
			});
			if (free == detail::connections.end() && fresh == nullptr) {
				is_fresh_needed = true;
			} else if (detail::has_room(detail::holds, 1) && (free != detail::connections.end() || detail::has_room(detail::connections, 1))) {
				auto *const connection = free != detail::connections.end() ? *free : fresh;
				if (connection == fresh) {
					detail::connections.push_back(fresh);
					fresh = nullptr;
				}
				const auto index = static_cast<std::uint32_t>(std::ranges::find(detail::connections, connection) - detail::connections.begin());
				const auto listener_index = static_cast<std::uint32_t>(listener - detail::listeners.begin());
				for (auto &ring : connection->rings) {
					ring.first = 0;
					ring.used = 0;
					ring.taken = 0;	// passed is empty: dropped when its side closed
				}
				connection->is_used = true;
				connection->holders[detail::CLIENT] = 1;
				connection->holders[detail::SERVER] = 0;
				connection->is_closed[detail::CLIENT] = false;
				connection->is_closed[detail::SERVER] = false;
				connection->listener = listener_index;
				connection->listener_generation = (*listener)->generation;
				connection->arrival = ++detail::arrivals;
				connection->client_program = program;
				connection->client_clearance = clearance;
				const auto number = detail::stream_number(index, connection->generation, detail::CLIENT);
				detail::holds.push_back({program, detail::What::STREAM, number, 1});
				detail::wake(detail::What::LISTENER, detail::listener_number(listener_index, (*listener)->generation));
				stream = static_cast<::sockets::Stream>(number);
				break;
			}
		}
		if (is_fresh_needed) {
			fresh = new (std::nothrow) detail::Connection{};
			auto *const to_client = fresh == nullptr ? nullptr : new (std::nothrow) char[SOCKET_BUFFER];
			auto *const to_server = to_client == nullptr ? nullptr : new (std::nothrow) char[SOCKET_BUFFER];
			if (to_server == nullptr) {
				delete[] to_client;
				delete fresh;
				return static_cast<std::uint32_t>(SocketError::NO_MEMORY) + 1;
			}
			fresh->rings[detail::CLIENT].bytes = to_client;
			fresh->rings[detail::SERVER].bytes = to_server;
			fresh->listener = detail::NOT_WAITING;
		}
	}
	if (fresh != nullptr) {
		delete[] fresh->rings[detail::CLIENT].bytes;
		delete[] fresh->rings[detail::SERVER].bytes;
		delete fresh;
	}
	return result;
}

std::uint32_t accept(const std::uint32_t program, const ::sockets::Listener listener, Accepted &accepted)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(listener);
	for (;;) {
		detail::make_room(detail::holds, 1);
		const qos::SpinLock::Hold hold{detail::lock};
		const auto *const entry = detail::listener_of(number);
		if (entry == nullptr || detail::held(program, detail::What::LISTENER, number) == nullptr) {
			return static_cast<std::uint32_t>(SocketError::NOT_YOURS) + 1;
		}
		const auto index = number & detail::INDEX_MASK;
		detail::Connection *oldest = nullptr;
		std::uint32_t oldest_index = 0;
		for (std::uint32_t i = 0; i < detail::connections.size(); ++i) {
			auto *const connection = detail::connections[i];
			if (connection->is_used && connection->listener == index && connection->listener_generation == entry->generation
				&& (oldest == nullptr || connection->arrival < oldest->arrival)) {
				oldest = connection;
				oldest_index = i;
			}
		}
		if (oldest == nullptr) {
			return NOT_YET;
		}
		if (!detail::has_room(detail::holds, 1)) {
			continue;
		}
		oldest->listener = detail::NOT_WAITING;
		oldest->holders[detail::SERVER] = 1;
		const auto stream = detail::stream_number(oldest_index, oldest->generation, detail::SERVER);
		detail::holds.push_back({program, detail::What::STREAM, stream, 1});
		accepted = Accepted{static_cast<::sockets::Stream>(stream), oldest->client_program, oldest->client_clearance};
		return 0;
	}
}

std::uint32_t send(const std::uint32_t program, const ::sockets::Stream stream, const std::span<const std::byte> data,
	const std::span<const Passed> passed)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(stream);
	for (;;) {
		detail::Ring *growing = nullptr;	// its passed must have room first
		{
			const qos::SpinLock::Hold hold{detail::lock};
			std::uint32_t side = 0;
			auto *const connection = detail::connection_of(number, side);
			if (connection == nullptr || detail::held(program, detail::What::STREAM, number) == nullptr
				|| connection->is_closed[1 - side]) {
				return FAILED;
			}
			if (data.empty()) {
				return 0;
			}
			auto &ring = connection->rings[1 - side];
			auto room = detail::room_in(ring);
			const auto index = number >> 1 & detail::INDEX_MASK;
			if (!std::ranges::all_of(passed, [&](const Passed &thing) { return detail::is_passable(program, thing, index); })) {
				return NOT_PASSED;
			}
			const auto passed_room = passed.size() * PASSED_ROOM;
			if (room == 0 || room < passed_room + 1) {
				return NOT_YET;
			}
			if (!detail::has_room(ring.passed, passed.size())) {
				growing = &ring;
			} else {
				for (const auto &thing : passed) {
					ring.passed.push_back({ring.taken + ring.used, thing});
					std::uint32_t passed_side = 0;
					if (thing.kind == PassedKind::STREAM) {
						++detail::connection_of(thing.number, passed_side)->holders[passed_side];
					} else if (thing.kind == PassedKind::LISTENER) {
						++detail::listener_of(thing.number)->holders;
					}
				}
				room -= static_cast<std::uint32_t>(passed_room);
				const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(data.size(), room));
				const auto at = (ring.first + ring.used) % SOCKET_BUFFER;
				const auto until_end = std::min(count, SOCKET_BUFFER - at);
				memcpy(ring.bytes + at, data.data(), until_end);
				memcpy(ring.bytes, data.data() + until_end, count - until_end);
				ring.used += count;
				detail::wake(detail::What::STREAM, number ^ 1);	// the other side: something to receive
				return count;
			}
		}
		detail::make_room(growing->passed, passed.size());	// connections are never freed: growing stays valid
	}
}

std::uint32_t receive(const std::uint32_t program, const ::sockets::Stream stream, const std::span<std::byte> buffer,
	const std::span<Passed> passed, std::uint32_t &count)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(stream);
	count = 0;
	for (;;) {
		std::size_t arriving = 0;	// holds needed for the streams and listeners that arrive
		{
			const qos::SpinLock::Hold hold{detail::lock};
			std::uint32_t side = 0;
			auto *const connection = detail::connection_of(number, side);
			if (connection == nullptr || detail::held(program, detail::What::STREAM, number) == nullptr) {
				return FAILED;
			}
			auto &ring = connection->rings[side];
			if (ring.used == 0) {
				return connection->is_closed[1 - side] || buffer.empty() ? 0 : NOT_YET;
			}
			if (buffer.empty()) {
				return 0;
			}
			std::size_t riding = 0;	// on the next byte
			arriving = 0;
			while (riding < ring.passed.size() && ring.passed[riding].at == ring.taken) {
				const auto kind = ring.passed[riding].thing.kind;
				arriving += riding < passed.size() && kind != PassedKind::MEMORY ? 1 : 0;
				++riding;
			}
			if (detail::has_room(detail::holds, arriving)) {
				for (std::size_t i = 0; i < riding; ++i) {
					const auto entry = ring.passed.front();
					ring.passed.erase(ring.passed.begin());
					if (i >= passed.size()) {
						detail::let_go_in_flight(entry.thing);
						continue;
					}
					passed[i] = entry.thing;
					if (entry.thing.kind == PassedKind::STREAM) {
						detail::hold_arrived(program, detail::What::STREAM, entry.thing.number);
					} else if (entry.thing.kind == PassedKind::LISTENER) {
						detail::hold_arrived(program, detail::What::LISTENER, entry.thing.number);
					}
				}
				count = static_cast<std::uint32_t>(riding);
				const auto until_next = ring.passed.empty() ? ring.used : std::min(ring.used, ring.passed.front().at - ring.taken);
				const auto taken = static_cast<std::uint32_t>(std::min<std::size_t>(buffer.size(), until_next));
				const auto until_end = std::min(taken, SOCKET_BUFFER - ring.first);
				memcpy(buffer.data(), ring.bytes + ring.first, until_end);
				memcpy(buffer.data() + until_end, ring.bytes, taken - until_end);
				ring.first = (ring.first + taken) % SOCKET_BUFFER;
				ring.used -= taken;
				ring.taken += taken;
				detail::wake(detail::What::STREAM, number ^ 1);	// the other side: room to send
				return taken;
			}
		}
		detail::make_room(detail::holds, arriving);
	}
}

bool close(const std::uint32_t program, const ::sockets::Stream stream)
{
	namespace detail = fs::local_sockets::detail;
	const qos::SpinLock::Hold hold{detail::lock};
	auto *const entry = detail::held(program, detail::What::STREAM, static_cast<std::uint32_t>(stream));
	if (entry == nullptr) {
		return false;
	}
	detail::release(*entry, 1);
	detail::erase_released();
	return true;
}

bool close(const std::uint32_t program, const ::sockets::Listener listener)
{
	namespace detail = fs::local_sockets::detail;
	const qos::SpinLock::Hold hold{detail::lock};
	auto *const entry = detail::held(program, detail::What::LISTENER, static_cast<std::uint32_t>(listener));
	if (entry == nullptr) {
		return false;
	}
	detail::release(*entry, 1);
	detail::erase_released();
	return true;
}

std::uint32_t watch(const std::uint32_t program, const std::span<::sockets::WaitFor> things)
{
	namespace detail = fs::local_sockets::detail;
	const auto thread = threads::self();
	detail::make_room(detail::waiting, things.size());
	const qos::SpinLock::Hold hold{detail::lock};
	if (!detail::has_room(detail::waiting, things.size())) {
		return ::sockets::NOT_WATCHED;
	}
	for (const auto &thing : things) {
		if (thing.kind == ::sockets::Kind::EVENTS) {
			continue;	// events::prepare_wait's
		}
		const auto what = thing.kind == ::sockets::Kind::LISTENER ? detail::What::LISTENER : detail::What::STREAM;
		detail::waiting.push_back({program, thread, what, thing.handle});
	}
	return detail::look(program, things);	// what came in between isn't missed
}

void unwatch(const std::uint32_t program)
{
	namespace detail = fs::local_sockets::detail;
	const auto thread = threads::self();
	const qos::SpinLock::Hold hold{detail::lock};
	std::erase_if(detail::waiting, [&](const detail::Waiting &entry) {
		return entry.program == program && entry.thread == thread;
	});
}

std::uint32_t wait(const std::uint32_t program, const std::span<::sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = fs::local_sockets::detail;
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	const auto start = uptime::milliseconds();
	const bool has_events = std::ranges::contains(things, ::sockets::Kind::EVENTS, &::sockets::WaitFor::kind);
	for (;;) {
		std::uint32_t count = 0;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			count = detail::look(program, things);
		}
		const auto waited = uptime::milliseconds() - start;
		if (count != 0 || timeout_ms == 0 || (timeout_ms != ::sockets::NO_TIME_LIMIT && waited >= timeout_ms)) {
			return count;
		}
		if (!(has_events ? events::prepare_wait(events::caller_mailbox()) : threads::prepare_wake())) {
			uptime::nap(1000);	// no flow to block (the program ends, or no room): the caller asks again
			const qos::SpinLock::Hold hold{detail::lock};
			return detail::look(program, things);
		}
		count = watch(program, things);
		if (count == 0) {
			const auto left = timeout_ms == ::sockets::NO_TIME_LIMIT ? 0 : timeout_ms - waited;
			static_cast<void>(threads::wait_for_wake(std::min(left, LONGEST_MS) * 1000));	// 0: no limit
		} else {
			threads::cancel_wake();
		}
		unwatch(program);
		if (count == ::sockets::NOT_WATCHED) {
			count = 0;
		}
		if (count != 0) {
			return count;
		}
	}
}

bool inherit(const std::uint32_t program, const std::uint32_t from)
{
	namespace detail = fs::local_sockets::detail;
	for (;;) {
		std::size_t wanted = 0;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			wanted = static_cast<std::size_t>(std::ranges::count(detail::holds, from, &detail::Held::program));
		}
		if (wanted == 0) {
			return true;
		}
		detail::make_room(detail::holds, wanted);
		const qos::SpinLock::Hold hold{detail::lock};
		const auto size = detail::holds.size();
		if (static_cast<std::size_t>(std::ranges::count(detail::holds, from, &detail::Held::program)) != wanted
			|| !detail::has_room(detail::holds, wanted)) {
			continue;	// changed meanwhile
		}
		for (std::size_t i = 0; i < size; ++i) {
			const auto entry = detail::holds[i];	// a copy: push_back below moves nothing (there is room), but to be plain
			if (entry.program != from) {
				continue;
			}
			detail::holds.push_back({program, entry.what, entry.number, entry.count});
			std::uint32_t side = 0;
			if (entry.what == detail::What::STREAM) {
				if (auto *const connection = detail::connection_of(entry.number, side)) {
					connection->holders[side] += entry.count;
				}
			} else if (auto *const listener = detail::listener_of(entry.number)) {
				listener->holders += entry.count;
			}
		}
		return true;
	}
}

} // namespace fs::local_sockets
