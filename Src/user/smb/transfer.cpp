#include "transfer.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace smb::transfer::detail {

// Read and written at once: fs flushes each write to the disk
constexpr std::uint32_t PIECE = 256 * 1024;

// A descriptor of this side, the standard stream for "-"
class Local {
public:
	Local(const std::string &path, const int flags, const int standard)
		: descriptor_{path == "-" ? standard : open(path.c_str(), flags, 0644)}, is_own_{path != "-"}
	{
	}
	~Local()
	{
		if (is_own_ && descriptor_ >= 0) {
			close(descriptor_);
		}
	}
	Local(const Local &) = delete;
	Local &operator=(const Local &) = delete;
	int descriptor() const { return descriptor_; }

private:
	int descriptor_;
	bool is_own_;
};

// A file of the share
class Remote {
public:
	Remote(const Connection &connection, const std::string &path, const int flags)
		: context_{connection.context()}, file_{smb2_open(context_, path.c_str(), flags)}
	{
	}
	~Remote() { close(); }
	Remote(const Remote &) = delete;
	Remote &operator=(const Remote &) = delete;
	smb2fh *file() const { return file_; }
	bool close()
	{
		auto *const file = file_;
		file_ = nullptr;
		return file == nullptr || smb2_close(context_, file) == 0;
	}

private:
	smb2_context *context_;
	smb2fh *file_;
};

std::unexpected<std::string> local_error(const std::string &path)
{
	return std::unexpected{path + ": " + strerror(errno)};
}

std::unexpected<std::string> remote_error(const Connection &connection, const std::string &path)
{
	return std::unexpected{path + ": " + connection.error()};
}

// Until piece is full or the input ends: the bytes, or -1
ssize_t fill(const int descriptor, std::vector<std::uint8_t> &piece)
{
	std::size_t have = 0;
	while (have < piece.size()) {
		const auto got = read(descriptor, piece.data() + have, piece.size() - have);
		if (got < 0) {
			return -1;
		}
		if (got == 0) {
			break;
		}
		have += static_cast<std::size_t>(got);
	}
	return static_cast<ssize_t>(have);
}

bool write_all(const int descriptor, const std::uint8_t *data, std::size_t count)
{
	while (count != 0) {
		const auto written = write(descriptor, data, count);
		if (written <= 0) {
			return false;
		}
		data += written;
		count -= static_cast<std::size_t>(written);
	}
	return true;
}

} // namespace smb::transfer::detail

namespace smb {

std::expected<std::uint64_t, std::string> get(const Connection &connection, const std::string &path, const std::string &local)
{
	namespace detail = transfer::detail;
	// first, so that a wrong name leaves what is here alone
	const detail::Remote from{connection, path, O_RDONLY};
	if (from.file() == nullptr) {
		return detail::remote_error(connection, path);
	}
	const detail::Local to{local, O_WRONLY | O_CREAT | O_TRUNC, STDOUT_FILENO};
	if (to.descriptor() < 0) {
		return detail::local_error(local);
	}
	std::vector<std::uint8_t> piece(detail::PIECE);
	const auto most = std::min(smb2_get_max_read_size(connection.context()), detail::PIECE);
	std::uint64_t done = 0;
	for (bool is_at_end = false; !is_at_end;) {
		std::uint32_t have = 0;
		while (have < piece.size()) {
			const auto wanted = std::min(most, static_cast<std::uint32_t>(piece.size()) - have);
			const auto got = smb2_pread(connection.context(), from.file(), piece.data() + have, wanted, done + have);
			if (got < 0) {
				return detail::remote_error(connection, path);
			}
			if (got == 0) {
				is_at_end = true;
				break;
			}
			have += static_cast<std::uint32_t>(got);
		}
		if (!detail::write_all(to.descriptor(), piece.data(), have)) {
			return detail::local_error(local);
		}
		done += have;
	}
	return done;
}

std::expected<std::uint64_t, std::string> put(const Connection &connection, const std::string &local, const std::string &path)
{
	namespace detail = transfer::detail;
	const detail::Local from{local, O_RDONLY, STDIN_FILENO};
	if (from.descriptor() < 0) {
		return detail::local_error(local);
	}
	detail::Remote to{connection, path, O_WRONLY | O_CREAT | O_TRUNC};
	if (to.file() == nullptr) {
		return detail::remote_error(connection, path);
	}
	std::vector<std::uint8_t> piece(detail::PIECE);
	const auto most = std::min(smb2_get_max_write_size(connection.context()), detail::PIECE);
	std::uint64_t done = 0;
	for (;;) {
		const auto have = detail::fill(from.descriptor(), piece);
		if (have < 0) {
			return detail::local_error(local);
		}
		if (have == 0) {
			break;
		}
		for (std::uint32_t at = 0; at < static_cast<std::uint32_t>(have);) {
			const auto written = smb2_pwrite(connection.context(), to.file(), piece.data() + at,
				std::min(most, static_cast<std::uint32_t>(have) - at), done + at);
			if (written <= 0) {
				return detail::remote_error(connection, path);
			}
			at += static_cast<std::uint32_t>(written);
		}
		done += static_cast<std::uint64_t>(have);
	}
	if (!to.close()) {
		return detail::remote_error(connection, path);
	}
	return done;
}

} // namespace smb
