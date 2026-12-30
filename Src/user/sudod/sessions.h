#pragma once
// One caller of sudod, from its connection to the end of its command: the
// request, the challenge, the signature checked against etc/sudo_allow, the
// command started and relayed (Docs/Sudo.md).
#include "commands.h"
#include "protocol.h"

#include "qos/modules/fs.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace sudod::sessions {

class Session {
public:
	explicit Session(const fs::Accepted &accepted);
	~Session();
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	// Everything that can move now, moved; false once the session is over
	bool step();

	sockets::Stream stream() const { return accepted_.stream; }
	bool has_output() const { return !outbox_.empty(); }
	// Whether it must be looked at again soon without its socket saying so:
	// a command runs, or a refusal waits
	bool is_busy() const { return command_ != nullptr || refusal_at_.has_value(); }

private:
	bool receive();
	bool flush();
	bool handle(const sudo::protocol::Frame &frame);
	void challenge(const std::string &payload);
	void check(const std::string &signature);
	void change_user(const sudo::protocol::Frame &frame);
	void refuse(std::string_view why);
	void send(sudo::protocol::Kind kind, std::string_view payload);

	fs::Accepted accepted_;
	std::string received_;
	std::string outbox_;
	std::string request_payload_;
	std::optional<sudo::protocol::Request> request_;
	std::string challenge_;		// empty: none outstanding (each is used once)
	std::uint32_t failures_ = 0;
	std::optional<std::chrono::nanoseconds> refusal_at_;	// a refusal is sent no sooner
	std::string refusal_;
	bool is_closing_ = false;	// after what is in outbox_
	bool is_far_end_closed_ = false;
	std::unique_ptr<commands::Command> command_;
};

} // namespace sudod::sessions
