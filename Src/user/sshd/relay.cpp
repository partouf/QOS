#include "relay.h"

#include "../compat/posix/readiness.h"
#include "qos/modules/netsockets.h"

#include <libssh/server.h>
#include <poll.h>
#include <time.h>

#include <algorithm>
#include <cstddef>

namespace sshd::relay::detail {

constexpr std::int64_t ASK_AFTER = 60;	// seconds

std::int64_t seconds_now()
{
	timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}

} // namespace sshd::relay::detail

namespace sshd::relay {

void wait(const Client &client, const std::span<const sockets::WaitFor> others, const std::uint32_t milliseconds)
{
	namespace readiness = qos::posix::readiness;
	constexpr std::uint32_t REST = 50;	// milliseconds, without a socket to wait for (the client is leaving)
	const bool has_output = (ssh_get_poll_flags(client.session) & SSH_WRITE_PENDING) != 0;
	pollfd socket{.fd = ssh_get_fd(client.session), .events = static_cast<short>(POLLIN | (has_output ? POLLOUT : 0)), .revents = 0};
	if (readiness::ready_now(&socket, 1) != 0) {
		return;
	}
	auto things = readiness::targets_of(&socket, 1).sockets;
	auto limit = things.empty() ? std::min(milliseconds, REST) : milliseconds;
	things.insert(things.end(), others.begin(), others.end());
	const auto until_asking = std::clamp<std::int64_t>(client.asked_at + detail::ASK_AFTER - detail::seconds_now(), 0, detail::ASK_AFTER);
	limit = std::min(limit, static_cast<std::uint32_t>(until_asking * 1000));
	static_cast<void>(netsockets::wait(things, limit));
}

bool look(Client &client)
{
	const auto &[event, session, channel, asked_at] = client;
	if (const auto now = detail::seconds_now(); now - asked_at >= detail::ASK_AFTER) {
		if (asked_at != 0) {
			ssh_send_keepalive(session);
		}
		client.asked_at = now;
	}
	return ssh_event_dopoll(event, 0) != SSH_ERROR && ssh_is_connected(session) != 0
		&& ssh_channel_is_closed(channel) == 0;
}

bool send(const ssh_channel channel, std::string_view text, const bool is_error)
{
	while (!text.empty()) {
		const auto size = static_cast<std::uint32_t>(text.size());
		const int written = is_error ? ssh_channel_write_stderr(channel, text.data(), size)
					     : ssh_channel_write(channel, text.data(), size);
		if (written <= 0) {
			return false;
		}
		text.remove_prefix(static_cast<std::size_t>(written));
	}
	return true;
}

bool receive(const ssh_channel channel, std::string &text)
{
	char buffer[4096];
	const int count = ssh_channel_read_nonblocking(channel, buffer, sizeof(buffer), 0);
	if (count <= 0) {
		return false;
	}
	text.append(buffer, static_cast<std::size_t>(count));
	return true;
}

} // namespace sshd::relay
