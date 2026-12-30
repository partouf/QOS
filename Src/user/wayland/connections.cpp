// The daemon's clients on QOS (connections.h)

#include "connections.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <array>

namespace wayland::daemon::detail {

constexpr std::size_t RECEIVE_BYTES = 4096;
// What one sendmsg of a libwayland client carries at most (its MAX_FDS_OUT)
constexpr std::size_t MOST_PASSED_AT_ONCE = 28;

void close_passed(const fs::Passed &passed)
{
	if (passed.kind == fs::PassedKind::STREAM) {
		static_cast<void>(fs::close_socket(sockets::Stream{passed.number}));
	} else if (passed.kind == fs::PassedKind::LISTENER) {
		static_cast<void>(fs::close_listener(sockets::Listener{passed.number}));
	}
}

} // namespace wayland::daemon::detail

namespace wayland::daemon {

PassedHandles::~PassedHandles()
{
	for (const auto &held : held_) {
		detail::close_passed(held.passed);
	}
}

wire::Handle PassedHandles::take(const fs::Passed &passed)
{
	return hold(passed);
}

std::optional<fs::Passed> PassedHandles::give(const wire::Handle handle)
{
	return remove(handle);
}

std::unique_ptr<server::PoolMemory> PassedHandles::open_pool(const wire::Handle handle, const std::uint32_t size)
{
	const auto passed = remove(handle);
	if (!passed || passed->kind != fs::PassedKind::MEMORY) {
		if (passed) {
			detail::close_passed(*passed);
		}
		return nullptr;
	}
	return SharedPool::map(places_, passed->number, passed->pages, size);
}

std::optional<wire::Handle> PassedHandles::share(const std::span<const std::byte> bytes)
{
	const auto *const copy = copies_.copy_of(bytes);
	const auto passed = copy != nullptr ? copy->pass() : std::nullopt;
	if (!passed) {
		return std::nullopt;
	}
	return hold(*passed);
}

void PassedHandles::drop(const wire::Handle handle)
{
	if (const auto passed = remove(handle)) {
		detail::close_passed(*passed);
	}
}

std::optional<fs::Passed> PassedHandles::remove(const wire::Handle handle)
{
	const auto found = std::ranges::find(held_, handle, &Held::handle);
	if (found == held_.end()) {
		return std::nullopt;
	}
	const auto passed = found->passed;
	held_.erase(found);
	return passed;
}

wire::Handle PassedHandles::hold(const fs::Passed &passed)
{
	const wire::Handle handle{next_++};
	held_.push_back({handle, passed});
	return handle;
}

Connections::Connection::Connection(server::Server &server, const fs::Accepted &accepted, Places &places, SharedCopies &copies)
	: stream{accepted.stream}, program{accepted.program}, handles{places, copies},
	  client{std::make_unique<server::Client>(server, handles)}
{
}

std::unique_ptr<Connections> Connections::listen(server::Server &server)
{
	sockets::Listener listener = sockets::Listener::NONE;
	if (fs::listen(SOCKET_NAME, listener) != 0) {
		return nullptr;
	}
	return std::unique_ptr<Connections>{new Connections{server, listener}};
}

Connections::~Connections()
{
	for (const auto &connection : connections_) {
		static_cast<void>(fs::close_socket(connection->stream));
	}
	connections_.clear();
	static_cast<void>(fs::close_listener(listener_));
}

void Connections::take_in(const std::uint32_t timeout_ms)
{
	std::vector<sockets::WaitFor> things{
		{.kind = sockets::Kind::LISTENER, .handle = static_cast<std::uint32_t>(listener_), .events = sockets::READABLE, .ready = 0},
		{.kind = sockets::Kind::EVENTS, .handle = 0, .events = sockets::READABLE, .ready = 0},
	};
	const auto first_stream = things.size();
	for (const auto &connection : connections_) {
		// one that is ending isn't read any more: only its error goes out
		const auto events = (connection->client != nullptr ? sockets::READABLE : 0) | (connection->unsent.empty() ? 0 : sockets::WRITABLE);
		things.push_back({.kind = sockets::Kind::STREAM, .handle = static_cast<std::uint32_t>(connection->stream), .events = events, .ready = 0});
	}
	if (fs::wait_sockets(things, timeout_ms) == 0) {
		return;
	}
	if ((things[0].ready & sockets::READABLE) != 0) {
		accept_all();
	}
	for (auto i = first_stream; i < things.size(); ++i) {
		if ((things[i].ready & sockets::READABLE) != 0) {
			receive(*connections_[i - first_stream]);
		}
	}
}

void Connections::send_out()
{
	for (const auto &connection : connections_) {
		if (connection->client != nullptr) {
			take_output(*connection);
			if (connection->client->is_broken()) {
				connection->client.reset();	// its windows go now; the error still goes out
				connection->is_ending = true;
			}
		}
		send(*connection);
	}
	close_ended();
}

// The client's output into unsent. Its handles ride on the first byte of
// what it adds, so each arrives with or before the message that names it.
void Connections::take_output(Connection &connection)
{
	auto &output = connection.client->output();
	const auto at = connection.unsent.size();
	connection.unsent.insert(connection.unsent.end(), output.bytes.begin(), output.bytes.end());
	for (const auto handle : output.handles) {
		if (const auto passed = connection.handles.give(handle)) {
			connection.unsent_things.push_back({at, *passed});
		}
	}
	output.bytes.clear();
	output.handles.clear();
}

void Connections::send(Connection &connection)
{
	while (!connection.unsent.empty()) {
		std::vector<fs::Passed> things;
		auto next = connection.unsent_things.begin();
		for (; next != connection.unsent_things.end() && next->at == 0; ++next) {
			things.push_back(next->passed);
		}
		const auto until = next != connection.unsent_things.end() ? next->at : connection.unsent.size();
		const auto bytes = std::span<const std::byte>{connection.unsent}.first(until);
		const auto sent = things.empty() ? fs::send(connection.stream, bytes) : fs::send(connection.stream, bytes, things);
		if (sent == fs::NOT_YET) {
			return;
		}
		if (sent == fs::FAILED || sent == fs::NOT_PASSED || sent == 0) {
			connection.unsent.clear();
			connection.unsent_things.clear();
			connection.is_ending = true;
			return;
		}
		connection.unsent.erase(connection.unsent.begin(), connection.unsent.begin() + sent);
		connection.unsent_things.erase(connection.unsent_things.begin(), next);
		for (auto &thing : connection.unsent_things) {
			thing.at -= sent;
		}
	}
}

void Connections::accept_all()
{
	fs::Accepted accepted;
	while (fs::accept(listener_, accepted) == 0) {
		connections_.push_back(std::make_unique<Connection>(server_, accepted, places_, copies_));
	}
}

void Connections::receive(Connection &connection)
{
	std::array<std::byte, detail::RECEIVE_BYTES> buffer;
	std::array<fs::Passed, detail::MOST_PASSED_AT_ONCE> passed;
	std::vector<wire::Handle> handles;
	while (connection.client != nullptr) {
		std::uint32_t passed_count = 0;
		const auto count = fs::receive(connection.stream, buffer, passed, passed_count);
		if (count == fs::NOT_YET) {
			return;
		}
		handles.clear();
		for (std::size_t i = 0; i < std::min<std::size_t>(passed_count, passed.size()); ++i) {
			handles.push_back(connection.handles.take(passed[i]));
		}
		// more than fit were let go: the client's messages would miss them
		if (count == 0 || count == fs::FAILED || passed_count > passed.size()) {
			connection.client.reset();	// the client went: its objects and windows with it
			connection.is_ending = true;
			return;
		}
		static_cast<void>(connection.client->receive(std::span{buffer}.first(count), handles));
	}
}

void Connections::close_ended()
{
	std::erase_if(connections_, [](const std::unique_ptr<Connection> &connection) {
		if (!connection->is_ending || !connection->unsent.empty()) {
			return false;
		}
		static_cast<void>(fs::close_socket(connection->stream));
		return true;
	});
}

} // namespace wayland::daemon
