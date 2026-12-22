// Files on the build machine (see host_files.h)
#include "host_files.h"

#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace qossign::host_files {

std::optional<std::vector<std::uint8_t>> read(const std::string &path)
{
	const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (file < 0) {
		return std::nullopt;
	}
	std::vector<std::uint8_t> bytes;
	std::uint8_t buffer[65536];
	for (;;) {
		const auto got = ::read(file, buffer, sizeof(buffer));
		if (got < 0) {
			::close(file);
			return std::nullopt;
		}
		if (got == 0) {
			break;
		}
		bytes.insert(bytes.end(), buffer, buffer + got);
	}
	::close(file);
	return bytes;
}

bool replace(const std::string &path, const std::span<const std::uint8_t> bytes, const unsigned mode)
{
	struct stat existing{};
	const auto file_mode = ::stat(path.c_str(), &existing) == 0 ? existing.st_mode & 07777 : mode;
	const auto temporary = path + ".new";
	const int file = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, file_mode);
	if (file < 0) {
		return false;
	}
	std::size_t done = 0;
	while (done < bytes.size()) {
		const auto written = ::write(file, bytes.data() + done, bytes.size() - done);
		if (written <= 0) {
			::close(file);
			::unlink(temporary.c_str());
			return false;
		}
		done += static_cast<std::size_t>(written);
	}
	if (::fchmod(file, file_mode) != 0 || ::fsync(file) != 0 || ::close(file) != 0
		|| ::rename(temporary.c_str(), path.c_str()) != 0) {
		::unlink(temporary.c_str());
		return false;
	}
	return true;
}

bool exists(const std::string &path)
{
	struct stat status{};
	return ::lstat(path.c_str(), &status) == 0;
}

} // namespace qossign::host_files
