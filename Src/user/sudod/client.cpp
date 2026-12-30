#include "client.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace sudod::client {

Connection::Connection() : is_open_{fs::open_socket(sudo::protocol::SOCKET, stream_) == 0} {}

Connection::~Connection()
{
	if (is_open_) {
		static_cast<void>(fs::close_socket(stream_));
	}
}

bool Connection::send(const sudo::protocol::Kind kind, const std::string_view payload)
{
	auto out = sudo::protocol::frame(kind, payload);
	for (std::size_t at = 0; is_open_ && at < out.size();) {
		const auto sent = fs::send(stream_, std::as_bytes(std::span{out}.subspan(at)));
		if (sent == 0 || sent == fs::FAILED) {
			return false;
		}
		if (sent == fs::NOT_YET) {
			wait(sockets::WRITABLE);
		} else {
			at += sent;
		}
	}
	return is_open_;
}

std::optional<sudo::protocol::Frame> Connection::receive()
{
	constexpr std::uint32_t PIECE = 4096;
	while (is_open_) {
		bool is_too_big = false;
		if (auto frame = sudo::protocol::take_frame(received_, fs::SOCKET_BUFFER, is_too_big); frame || is_too_big) {
			return frame;
		}
		char buffer[PIECE];
		const auto got = fs::receive(stream_, std::as_writable_bytes(std::span{buffer}));
		if (got == 0 || got == fs::FAILED) {
			break;
		}
		if (got == fs::NOT_YET) {
			wait(sockets::READABLE);
		} else {
			received_.append(buffer, got);
		}
	}
	return std::nullopt;
}

void Connection::queue(const sudo::protocol::Kind kind, const std::string_view payload)
{
	queued_ += sudo::protocol::frame(kind, payload);
}

bool Connection::step()
{
	while (is_open_ && !queued_.empty()) {
		const auto sent = fs::send(stream_, std::as_bytes(std::span{queued_.data(), queued_.size()}));
		if (sent == fs::NOT_YET) {
			break;
		}
		if (sent == 0 || sent == fs::FAILED) {
			return false;
		}
		queued_.erase(0, sent);
	}
	while (is_open_ && received_.size() < fs::SOCKET_BUFFER) {	// the rest once this was taken
		char buffer[4096];
		const auto got = fs::receive(stream_, std::as_writable_bytes(std::span{buffer}));
		if (got == fs::NOT_YET) {
			return true;
		}
		if (got == 0 || got == fs::FAILED) {
			return false;
		}
		received_.append(buffer, got);
	}
	return is_open_;
}

std::optional<sudo::protocol::Frame> Connection::take()
{
	bool is_too_big = false;
	return sudo::protocol::take_frame(received_, fs::SOCKET_BUFFER, is_too_big);
}

sockets::WaitFor Connection::waits_for() const
{
	return {sockets::Kind::LOCAL_STREAM, static_cast<std::uint32_t>(stream_),
		sockets::READABLE | (queued_.empty() ? 0 : sockets::WRITABLE), 0};
}

void Connection::wait(const std::uint32_t what) const
{
	sockets::WaitFor things[1]{{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream_), what, 0}};
	static_cast<void>(fs::wait_sockets(things, sockets::NO_TIME_LIMIT));
}

std::string why_refused(const std::optional<sudo::protocol::Frame> &answer)
{
	return answer && answer->kind == sudo::protocol::Kind::REFUSED ? answer->payload
		: "sbin/sudod ended the connection (one of before this request?)";
}

std::optional<std::string> ask(const sudo::protocol::Kind kind, const std::vector<std::string> &words)
{
	Connection connection;
	if (!connection.is_open()) {
		return "sbin/sudod doesn't run";
	}
	connection.send(kind, sudo::protocol::encode_words(words));
	const auto answer = connection.receive();
	return answer && answer->kind == sudo::protocol::Kind::DONE ? std::nullopt : std::optional{why_refused(answer)};
}

} // namespace sudod::client
