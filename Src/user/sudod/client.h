#pragma once
// Talking to sbin/sudod (protocol.h), for bin/passwd, sbin/sudokey and
// bin/login
#include "protocol.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sudod::client {

// Each call waits as long as it takes
class Connection {
public:
	Connection();
	~Connection();
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;

	bool is_open() const { return is_open_; }
	bool send(sudo::protocol::Kind kind, std::string_view payload);
	// Nothing once sudod is gone
	std::optional<sudo::protocol::Frame> receive();

private:
	void wait(std::uint32_t what) const;

	sockets::Stream stream_{};
	bool is_open_;
	std::string received_;
};

// What a REFUSED says, or that there was no answer
std::string why_refused(const std::optional<sudo::protocol::Frame> &answer);

// A change to a user, waited for: nothing if it is done, else why not
std::optional<std::string> ask(sudo::protocol::Kind kind, const std::vector<std::string> &words);

} // namespace sudod::client
