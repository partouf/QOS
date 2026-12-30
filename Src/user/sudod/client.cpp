#include "client.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <span>

namespace sudod::client {

std::optional<std::string> ask(const sudo::protocol::Kind kind, const std::vector<std::string> &words)
{
	constexpr auto GONE = "sbin/sudod ended the connection (one of before this request?)";
	constexpr std::uint32_t PIECE = 4096;
	sockets::Stream stream{};
	if (fs::open_socket(sudo::protocol::SOCKET, stream) != 0) {
		return "sbin/sudod doesn't run";
	}
	auto out = sudo::protocol::frame(kind, sudo::protocol::encode_words(words));
	std::string received;
	for (;;) {
		if (!out.empty()) {
			const auto sent = fs::send(stream, std::as_bytes(std::span{out.data(), out.size()}));
			if (sent == 0 || sent == fs::FAILED) {
				break;
			}
			if (sent != fs::NOT_YET) {
				out.erase(0, sent);
			}
		}
		char buffer[PIECE];
		const auto got = fs::receive(stream, std::as_writable_bytes(std::span{buffer}));
		if (got == 0 || got == fs::FAILED) {
			break;
		}
		if (got != fs::NOT_YET) {
			received.append(buffer, got);
			bool is_too_big = false;
			if (const auto answer = sudo::protocol::take_frame(received, fs::SOCKET_BUFFER, is_too_big)) {
				static_cast<void>(fs::close_socket(stream));
				return answer->kind == sudo::protocol::Kind::DONE ? std::nullopt : std::optional{answer->payload};
			}
			if (is_too_big) {
				break;
			}
			continue;
		}
		sockets::WaitFor things[1]{{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream),
			sockets::READABLE | (out.empty() ? 0u : sockets::WRITABLE), 0}};
		static_cast<void>(fs::wait_sockets(things, sockets::NO_TIME_LIMIT));
	}
	static_cast<void>(fs::close_socket(stream));
	return GONE;
}

} // namespace sudod::client
