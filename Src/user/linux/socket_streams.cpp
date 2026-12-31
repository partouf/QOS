// Sockets as a QOS program's standard streams (socket_streams.h)
#include "socket_streams.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace linux_layer::socket_streams::detail {

constexpr std::size_t AT_ONCE = 16 * 1024;

bool is_for_later() { return errno == EAGAIN || errno == EINTR; }

// Whether both descriptors are one open socket (2>&1)
bool is_same_socket(const int one, const int other)
{
	return qos::posix::descriptors::open_file_of(one) == qos::posix::descriptors::open_file_of(other);
}

// One read or write, whichever it is the time for; false when it is over
bool carry_some(Carried &stream)
{
	if (stream.start == stream.end) {
		const auto count = read(stream.from, stream.data.data(), stream.data.size());
		if (count <= 0) {
			return count < 0 && is_for_later();
		}
		stream.start = 0;
		stream.end = static_cast<std::size_t>(count);
	}
	const auto count = write(stream.to, stream.data.data() + stream.start, stream.end - stream.start);
	if (count < 0) {
		return is_for_later();
	}
	stream.start += static_cast<std::size_t>(count);
	return true;
}

// The pipe's end: the program sees the end of its input, or that nobody
// reads its output
void end(const Carried &stream) { close(stream.is_input ? stream.to : stream.from); }

} // namespace linux_layer::socket_streams::detail

namespace linux_layer::socket_streams {

Carrier::~Carrier()
{
	close_given();
	for (const auto &stream : carried_) {
		detail::end(stream);
	}
}

qos::posix::pipe_ends::Placed Carrier::place(const int descriptor, std::vector<qos::posix::descriptors::OpenFile> &handed)
{
	const bool is_input = descriptor == STDIN_FILENO;
	if (descriptor == STDERR_FILENO && pipe_of_[STDOUT_FILENO] != -1 && detail::is_same_socket(STDOUT_FILENO, STDERR_FILENO)) {
		pipe_of_[STDERR_FILENO] = pipe_of_[STDOUT_FILENO];	// one pipe: in the order written
	} else {
		int ends[2];
		if (pipe2(ends, O_NONBLOCK | O_CLOEXEC) != 0) {
			return {errno, {}};
		}
		const auto [own, given] = is_input ? std::pair{ends[1], ends[0]} : std::pair{ends[0], ends[1]};
		pipe_of_[descriptor] = given;
		given_.push_back(given);
		carried_.push_back({is_input ? descriptor : own, is_input ? own : descriptor, is_input,
			std::vector<char>(detail::AT_ONCE), 0, 0});
		fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK);
	}
	auto placed = qos::posix::pipe_ends::place(descriptor, qos::posix::descriptors::open_file_of(pipe_of_[descriptor]), handed);
	return placed ? std::move(*placed) : qos::posix::pipe_ends::Placed{EINVAL, {}};
}

void Carrier::close_given()
{
	for (const int descriptor : given_) {
		close(descriptor);
	}
	given_.clear();
}

bool Carrier::carry(const bool is_running, const int timeout_ms)
{
	std::erase_if(carried_, [is_running](const Carried &stream) {
		const bool is_over = stream.is_input && !is_running;
		if (is_over) {
			detail::end(stream);
		}
		return is_over;
	});
	std::vector<pollfd> looked_at;
	for (const auto &stream : carried_) {
		const bool is_empty = stream.start == stream.end;
		looked_at.push_back({.fd = is_empty ? stream.from : stream.to, .events = static_cast<short>(is_empty ? POLLIN : POLLOUT), .revents = 0});
	}
	if (poll(looked_at.data(), looked_at.size(), timeout_ms) > 0) {
		std::size_t index = 0;
		std::erase_if(carried_, [&looked_at, &index](Carried &stream) {
			const bool is_over = looked_at[index++].revents != 0 && !detail::carry_some(stream);
			if (is_over) {
				detail::end(stream);
			}
			return is_over;
		});
	}
	return std::ranges::any_of(carried_, [](const Carried &stream) { return !stream.is_input; });
}

} // namespace linux_layer::socket_streams
