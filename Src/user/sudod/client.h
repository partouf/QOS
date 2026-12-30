#pragma once
// Talking to sbin/sudod (protocol.h), for bin/passwd, sbin/sudokey, bin/login
// and sbin/sshd
#include "protocol.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sudod::client {

class Connection {
public:
	Connection();
	~Connection();
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;

	bool is_open() const { return is_open_; }
	// These two wait as long as it takes
	bool send(sudo::protocol::Kind kind, std::string_view payload);
	// Nothing once sudod is gone
	std::optional<sudo::protocol::Frame> receive();

	// These never wait: queue() keeps what doesn't go at once, and step() moves
	// what can move now, false once sudod is gone; then take() gives what came
	void queue(sudo::protocol::Kind kind, std::string_view payload);
	bool step();
	std::optional<sudo::protocol::Frame> take();
	// For netsockets::wait: something came, or what is queued can go
	sockets::WaitFor waits_for() const;

private:
	void wait(std::uint32_t what) const;

	sockets::Stream stream_{};
	bool is_open_;
	std::string received_;
	std::string queued_;
};

// What a REFUSED says, or that there was no answer
std::string why_refused(const std::optional<sudo::protocol::Frame> &answer);

// A change to a user, waited for: nothing if it is done, else why not
std::optional<std::string> ask(sudo::protocol::Kind kind, const std::vector<std::string> &words);

} // namespace sudod::client
