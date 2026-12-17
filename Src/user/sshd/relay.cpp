#include "relay.h"

#include <libssh/server.h>
#include <time.h>

#include <cstddef>

namespace sshd::relay::detail {

constexpr int BUSY = 10;	// milliseconds
constexpr int QUIET = 50;
constexpr std::uint32_t BUSY_LOOKS = 100;
constexpr std::int64_t ASK_AFTER = 60;	// seconds

std::int64_t seconds_now()
{
	timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}

} // namespace sshd::relay::detail

namespace sshd::relay {

int Pace::milliseconds() const
{
	return quiet_looks_ == 0 ? 0 : quiet_looks_ < detail::BUSY_LOOKS ? detail::BUSY : detail::QUIET;
}

void Pace::note(const bool has_moved)
{
	quiet_looks_ = has_moved ? 0 : quiet_looks_ + 1;
}

bool look(Client &client, const int milliseconds)
{
	const auto &[event, session, channel, asked_at] = client;
	if (const auto now = detail::seconds_now(); now - asked_at >= detail::ASK_AFTER) {
		if (asked_at != 0) {
			ssh_send_keepalive(session);
		}
		client.asked_at = now;
	}
	return ssh_event_dopoll(event, milliseconds) != SSH_ERROR && ssh_is_connected(session) != 0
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
