#pragma once
// One caller of sudod, from its connection to the end of its command: the
// request, the challenge, the signature checked against etc/sudo_allow, the
// command started and relayed (Docs/Sudo.md).
#include "commands.h"
#include "logins.h"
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
	// In how many milliseconds it must be looked at again without its socket
	// saying so: a command or a shell runs, or a refusal waits
	std::uint32_t patience() const;

private:
	bool receive();
	bool flush();
	bool handle(const sudo::protocol::Frame &frame);
	void challenge(const std::string &payload);
	void check(const std::string &signature);
	void make_host_key();
	void change_user(const sudo::protocol::Frame &frame);
	void log_in(const sudo::protocol::Frame &frame);
	void log_in_over_ssh(const std::string &payload);
	void relay();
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
	std::unique_ptr<logins::Login> login_;
	bool has_moved_ = false;	// something of the command's, at the last look
	bool tells_taken_ = false;	// SSH_LOGIN's: how much input the command took
};

} // namespace sudod::sessions
