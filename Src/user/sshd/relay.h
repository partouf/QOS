// Between a client and the program that runs for it
#pragma once

#include <libssh/libssh.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sshd::relay {

// How long to wait for the client between two looks at the program: briefly
// while something goes on, longer when it is quiet
class Pace {
public:
	int milliseconds() const;
	void note(bool has_moved);	// whether the last look moved anything

private:
	std::uint32_t quiet_looks_ = 0;
};

// A client logged in, with its one channel
struct Client {
	ssh_event event;
	ssh_session session;
	ssh_channel channel;
	std::int64_t asked_at = 0;	// seconds: look() asks now and then whether it is still there
};

// Take in what the client sends, waiting at most milliseconds for it; false
// once it has left. One that vanished (no power, no network) is found out
// too, after some minutes: what it is asked is never acknowledged.
bool look(Client &client, int milliseconds);

// All of text to the client; false if it has left
bool send(ssh_channel channel, std::string_view text, bool is_error);

// What the client sent meanwhile added to text; whether there was any
bool receive(ssh_channel channel, std::string &text);

} // namespace sshd::relay
