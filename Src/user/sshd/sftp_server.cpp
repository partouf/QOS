#include "sftp_server.h"
#include "sftp_handles.h"

#include <libssh/sftp.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace sshd::sftp_server::detail {

constexpr std::uint32_t LENGTH_BYTES = 4;
constexpr std::uint32_t MOST_BYTES = 256 * 1024;	// of a packet, as OpenSSH's sftp-server

// Stands for the standard output: libssh makes no channel without a client,
// and only passes it on to the three functions below
char stand_in;
const auto channel = reinterpret_cast<ssh_channel>(&stand_in);

bool write_all(std::span<const std::uint8_t> bytes)
{
	while (!bytes.empty()) {
		const auto count = write(STDOUT_FILENO, bytes.data(), bytes.size());
		if (count <= 0) {
			return false;
		}
		bytes = bytes.subspan(static_cast<std::size_t>(count));
	}
	return true;
}

bool read_all(std::span<std::uint8_t> bytes)
{
	while (!bytes.empty()) {
		const auto count = read(STDIN_FILENO, bytes.data(), bytes.size());
		if (count <= 0) {
			return false;
		}
		bytes = bytes.subspan(static_cast<std::size_t>(count));
	}
	return true;
}

// One whole packet, its length (big-endian) in front; empty at the end
std::vector<std::uint8_t> next_packet()
{
	std::vector<std::uint8_t> packet(LENGTH_BYTES);
	if (!read_all(packet)) {
		return {};
	}
	const std::uint32_t length = std::uint32_t{packet[0]} << 24 | std::uint32_t{packet[1]} << 16 | std::uint32_t{packet[2]} << 8 | packet[3];
	if (length == 0 || length > MOST_BYTES) {
		return {};
	}
	packet.resize(LENGTH_BYTES + length);
	return read_all(std::span{packet}.subspan(LENGTH_BYTES)) ? packet : std::vector<std::uint8_t>{};
}

} // namespace sshd::sftp_server::detail

extern "C" int __real_ssh_channel_write(ssh_channel channel, const void *data, uint32_t size);

extern "C" int __wrap_ssh_channel_write(ssh_channel channel, const void *data, uint32_t size)
{
	namespace detail = sshd::sftp_server::detail;
	if (channel != detail::channel) {
		return __real_ssh_channel_write(channel, data, size);
	}
	return detail::write_all({static_cast<const std::uint8_t *>(data), size}) ? static_cast<int>(size) : SSH_ERROR;
}

extern "C" int __real_ssh_channel_send_eof(ssh_channel channel);
extern "C" int __real_ssh_channel_close(ssh_channel channel);

extern "C" int __wrap_ssh_channel_send_eof(ssh_channel channel)
{
	return channel == sshd::sftp_server::detail::channel ? SSH_OK : __real_ssh_channel_send_eof(channel);
}

extern "C" int __wrap_ssh_channel_close(ssh_channel channel)
{
	return channel == sshd::sftp_server::detail::channel ? SSH_OK : __real_ssh_channel_close(channel);
}

namespace sshd::sftp_server {

int run()
{
	constexpr int FAILED = 1;
	const auto session = ssh_new();
	auto sftp = session != nullptr ? sftp_server_new(session, detail::channel) : nullptr;
	if (sftp == nullptr) {
		return FAILED;
	}
	sftp_handles::OpenedFiles files;
	for (auto packet = detail::next_packet(); !packet.empty(); packet = detail::next_packet()) {
		if (files.serve(session, detail::channel, packet, sftp) < 0) {
			return FAILED;
		}
	}
	return 0;
}

} // namespace sshd::sftp_server
