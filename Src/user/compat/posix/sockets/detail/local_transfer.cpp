// What goes over a local socket besides bytes (see local_transfer.h)
#include "sockets/detail/local_transfer.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "descriptors.h"
#include "sockets/local_sockets.h"
#include "shared_memory.h"
#include "qos/modules/fs.h"
#include "qos/modules/sockets.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qos::posix::local_sockets::detail {

namespace descriptors = qos::posix::descriptors;

// What fd passes as (SCM_RIGHTS); errno if it can't be passed
std::expected<fs::Passed, int> passed_of(const int fd)
{
	const auto *operations = descriptors::operations_of(fd);
	if (operations == nullptr) {
		return std::unexpected{EBADF};
	}
	if (operations == &qos::posix::shared_memory::OPERATIONS) {
		std::uint32_t token = 0;
		std::uint32_t pages = 0;
		if (!qos::posix::shared_memory::token_for_another(fd, token, pages)) {
			return std::unexpected{EINVAL};	// a memfd received from another: only its creator's token derives
		}
		return fs::Passed{fs::PassedKind::MEMORY, token, pages};
	}
	if (operations == &OPERATIONS) {
		const auto &socket = socket_at(descriptors::open_file_of(fd));
		const auto kind = socket.is_packets ? PACKETS : 0;
		if (socket.stage == Stage::CONNECTED) {
			return fs::Passed{fs::PassedKind::STREAM, static_cast<std::uint32_t>(socket.stream), kind};
		}
		if (socket.listener != ::sockets::Listener::NONE) {
			return fs::Passed{fs::PassedKind::LISTENER, static_cast<std::uint32_t>(socket.listener), kind};
		}
	}
	return std::unexpected{EINVAL};
}

// A received thing as a new descriptor; -1 if it can't be one
int descriptor_of(const fs::Passed &thing)
{
	int fd = -1;
	switch (thing.kind) {
	case fs::PassedKind::MEMORY:
		return qos::posix::shared_memory::adopt(thing.number, thing.pages);
	case fs::PassedKind::STREAM:
		fd = adopt(static_cast<::sockets::Stream>(thing.number), ::sockets::Listener::NONE, 0);
		break;
	case fs::PassedKind::LISTENER:
		fd = adopt(::sockets::Stream::NONE, static_cast<::sockets::Listener>(thing.number), 0);
		break;
	}
	if (fd >= 0) {
		socket_at(descriptors::open_file_of(fd)).is_packets = thing.pages == PACKETS;
	}
	return fd;
}

// One whole message of a SOCK_SEQPACKET socket: its length, then its bytes,
// passed things with the length. Once something went out the rest goes too
// (waiting for room without a limit): a message is never cut.
ssize_t send_packet(LocalSocket &socket, const bool is_nonblocking, const std::span<const std::byte> data,
	const std::span<const fs::Passed> passed)
{
	if (data.size() > std::numeric_limits<PacketLength>::max()) {
		return descriptors::failed(EMSGSIZE);
	}
	std::vector<std::byte> message(sizeof(PacketLength) + data.size());
	const auto length = static_cast<PacketLength>(data.size());
	std::memcpy(message.data(), &length, sizeof(length));
	std::memcpy(message.data() + sizeof(length), data.data(), data.size());
	std::size_t sent = 0;
	while (sent < message.size()) {
		const auto rest = std::span<const std::byte>{message}.subspan(sent);
		const auto taken = sent == 0 && !passed.empty() ? fs::send(socket.stream, rest, passed) : fs::send(socket.stream, rest);
		if (taken == fs::NOT_YET) {
			if (sent == 0 && (is_nonblocking || !wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream),
				::sockets::WRITABLE, socket.send_timeout_ms))) {
				return descriptors::failed(EAGAIN);
			}
			if (sent != 0) {
				static_cast<void>(wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream), ::sockets::WRITABLE, 0));
			}
			continue;
		}
		if (taken == fs::NOT_PASSED) {
			return descriptors::failed(EINVAL);
		}
		if (taken == fs::NO_SIZE) {
			return descriptors::failed(EPIPE);
		}
		sent += taken;
	}
	return static_cast<ssize_t>(data.size());
}

// Exactly into.size() bytes of the stream (waiting without a limit: the
// rest of a message that began); false if it ended first
bool receive_exactly(const ::sockets::Stream stream, std::span<std::byte> into)
{
	while (!into.empty()) {
		std::uint32_t none = 0;
		const auto taken = fs::receive(stream, into, {}, none);
		if (taken == fs::NOT_YET) {
			static_cast<void>(wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(stream), ::sockets::READABLE, 0));
			continue;
		}
		if (taken == fs::NO_SIZE || taken == 0) {
			return false;
		}
		into = into.subspan(taken);
	}
	return true;
}

// One whole message of a SOCK_SEQPACKET socket into into, what doesn't fit
// dropped (is_cut); passed things are the length's. 0: the end.
ssize_t receive_packet(LocalSocket &socket, const bool is_nonblocking, const std::span<std::byte> into,
	const std::span<fs::Passed> passed, std::uint32_t &count, bool &is_cut)
{
	is_cut = false;
	std::array<std::byte, sizeof(PacketLength)> header{};
	std::size_t got = 0;
	while (got == 0) {
		const auto taken = fs::receive(socket.stream, header, passed, count);
		if (taken == fs::NOT_YET) {
			if (is_nonblocking || !wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket.stream), ::sockets::READABLE,
				socket.receive_timeout_ms)) {
				return descriptors::failed(EAGAIN);
			}
			continue;
		}
		if (taken == fs::NO_SIZE) {
			return descriptors::failed(ENOTCONN);
		}
		if (taken == 0) {
			return 0;
		}
		got = taken;
	}
	if (!receive_exactly(socket.stream, std::span{header}.subspan(got))) {
		return descriptors::failed(ECONNRESET);
	}
	PacketLength length = 0;
	std::memcpy(&length, header.data(), sizeof(length));
	const auto kept = std::min<std::size_t>(length, into.size());
	if (!receive_exactly(socket.stream, into.first(kept))) {
		return descriptors::failed(ECONNRESET);
	}
	std::array<std::byte, 512> dropped;
	for (auto left = length - kept; left != 0;) {
		const auto part = std::min<std::size_t>(left, dropped.size());
		if (!receive_exactly(socket.stream, std::span{dropped}.first(part))) {
			return descriptors::failed(ECONNRESET);
		}
		left -= part;
	}
	is_cut = kept < length;
	return static_cast<ssize_t>(kept);
}

ssize_t send_passing(const descriptors::OpenFile file, const std::span<const std::byte> data, const int flags,
	const std::span<const fs::Passed> passed)
{
	auto *socket = socket_of(file);
	if (socket == nullptr) {
		return -1;
	}
	if (socket->stage == Stage::ENDED || socket->is_write_shut) {
		return descriptors::failed(EPIPE);
	}
	if (socket->stage != Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	const bool is_nonblocking = detail::is_nonblocking(file, flags);
	if (socket->is_packets) {
		return send_packet(*socket, is_nonblocking, data, passed);
	}
	std::size_t sent = 0;
	bool has_passed = passed.empty();
	while (sent < data.size()) {
		const auto rest = data.subspan(sent);
		const auto taken = has_passed ? fs::send(socket->stream, rest) : fs::send(socket->stream, rest, passed);
		if (taken == fs::NOT_YET) {
			if (is_nonblocking || !wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket->stream), ::sockets::WRITABLE,
				socket->send_timeout_ms)) {
				return sent != 0 ? static_cast<ssize_t>(sent) : descriptors::failed(EAGAIN);
			}
			continue;
		}
		if (taken == fs::NOT_PASSED) {
			return descriptors::failed(EINVAL);
		}
		if (taken == fs::NO_SIZE) {
			return sent != 0 ? static_cast<ssize_t>(sent) : descriptors::failed(EPIPE);
		}
		sent += taken;
		has_passed = true;
	}
	return static_cast<ssize_t>(sent);
}

// count: how many things came (more than passed holds: the rest dropped);
// is_cut: a message of a SOCK_SEQPACKET socket was longer than into
ssize_t receive_passing(const descriptors::OpenFile file, const std::span<std::byte> into, const int flags,
	const std::span<fs::Passed> passed, std::uint32_t &count, bool &is_cut)
{
	count = 0;
	is_cut = false;
	auto *socket = socket_of(file);
	if (socket == nullptr) {
		return -1;
	}
	if ((flags & MSG_PEEK) != 0) {
		return descriptors::failed(EOPNOTSUPP);
	}
	if (socket->stage == Stage::ENDED || socket->is_read_shut) {
		return 0;
	}
	if (socket->stage != Stage::CONNECTED) {
		return descriptors::failed(ENOTCONN);
	}
	const bool is_nonblocking = detail::is_nonblocking(file, flags);
	if (socket->is_packets) {
		return receive_packet(*socket, is_nonblocking, into, passed, count, is_cut);
	}
	for (;;) {
		const auto taken = fs::receive(socket->stream, into, passed, count);
		if (taken == fs::NOT_YET) {
			if (is_nonblocking || !wait_for(::sockets::Kind::STREAM, static_cast<std::uint32_t>(socket->stream), ::sockets::READABLE,
				socket->receive_timeout_ms)) {
				return descriptors::failed(EAGAIN);
			}
			continue;
		}
		if (taken == fs::NO_SIZE) {
			return descriptors::failed(ENOTCONN);
		}
		return static_cast<ssize_t>(taken);
	}
}

} // namespace qos::posix::local_sockets::detail
