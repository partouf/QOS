// sbin/update's daemon (see daemon.h)
#include "daemon.h"
#include "installing.h"
#include "protocol.h"

#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace update::daemon::detail {

constexpr std::uint32_t PIECE = 4096;

// One caller: its request as it comes, then the answer as it goes
class Session {
public:
	explicit Session(const fs::Accepted &accepted) : stream_{accepted.stream}, group_{accepted.group} {}
	~Session() { static_cast<void>(fs::close_socket(stream_)); }
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	sockets::Stream stream() const { return stream_; }
	bool is_answering() const { return !answer_.empty(); }

	// Received what came, answered once the request is whole, sent what
	// fits: false once it is done (or the caller is gone)
	bool step()
	{
		if (answer_.empty() && !receive()) {
			return false;
		}
		if (answer_.empty()) {
			take_request();
		}
		return answer_.empty() || send();
	}

private:
	bool receive()
	{
		char buffer[PIECE];
		for (;;) {
			const auto got = fs::receive(stream_, std::as_writable_bytes(std::span{buffer}));
			if (got == fs::NOT_YET) {
				return true;
			}
			if (got == 0 || got == fs::NO_SIZE) {
				return false;	// gone before its request was whole
			}
			received_.append(buffer, got);
		}
	}

	void take_request()
	{
		bool is_bad = false;
		const auto header = protocol::header_of(received_, is_bad);
		if (is_bad) {
			answer("refused: not a request");
			return;
		}
		if (!header || received_.size() - header->length < header->size) {
			return;	// more to come
		}
		const std::span file{reinterpret_cast<const std::uint8_t *>(received_.data() + header->length), header->size};
		const auto line = installing::install(header->target, file);
		qos::runtime::println("update: {} (for a program of group {})", line, group_);
		answer(line);
		received_.clear();
		received_.shrink_to_fit();
	}

	void answer(const std::string &line) { answer_ = line + "\n"; }

	bool send()
	{
		while (!answer_.empty()) {
			const auto sent = fs::send(stream_, std::as_bytes(std::span{answer_.data(), answer_.size()}));
			if (sent == fs::NOT_YET) {
				return true;
			}
			if (sent == 0 || sent == fs::NO_SIZE) {
				return false;
			}
			answer_.erase(0, sent);
		}
		return false;	// all said: done
	}

	sockets::Stream stream_;
	std::uint32_t group_;
	std::string received_;
	std::string answer_;
};

} // namespace update::daemon::detail

namespace update::daemon {

int serve()
{
	sockets::Listener listener{};
	if (fs::listen(protocol::SOCKET, listener) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "update: can't listen on the local socket {}", protocol::SOCKET);
		return 2;
	}
	std::vector<std::unique_ptr<detail::Session>> sessions;
	for (;;) {
		std::vector<sockets::WaitFor> things{{sockets::Kind::LISTENER, static_cast<std::uint32_t>(listener), sockets::READABLE, 0}};
		for (const auto &session : sessions) {
			things.push_back({sockets::Kind::STREAM, static_cast<std::uint32_t>(session->stream()),
				session->is_answering() ? sockets::WRITABLE : sockets::READABLE, 0});
		}
		static_cast<void>(fs::wait_sockets(things, sockets::NO_TIME_LIMIT));
		fs::Accepted accepted{};
		while (fs::accept(listener, accepted) == 0) {
			sessions.push_back(std::make_unique<detail::Session>(accepted));
		}
		std::erase_if(sessions, [](const auto &session) { return !session->step(); });
	}
}

} // namespace update::daemon
