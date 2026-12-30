// Between a client and the program that runs for it
#pragma once

#include "qos/modules/sockets.h"

#include <libssh/libssh.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace sshd::relay {

// A client logged in, with its one channel
struct Client {
	ssh_event event;
	ssh_session session;
	ssh_channel channel;
	std::int64_t asked_at = 0;	// seconds: look() asks now and then whether it is still there
};

// Until the client sent something, one of others is ready, look() has to ask
// it again whether it is there, or milliseconds passed
void wait(const Client &client, std::span<const sockets::WaitFor> others, std::uint32_t milliseconds);

// Take in what the client sent, without waiting for it; false once it has
// left. One that vanished (no power, no network) is found out
// too, after some minutes: what it is asked is never acknowledged.
bool look(Client &client);

// All of text to the client; false if it has left
bool send(ssh_channel channel, std::string_view text, bool is_error);

// What the client sent meanwhile added to text; whether there was any
bool receive(ssh_channel channel, std::string &text);

} // namespace sshd::relay
