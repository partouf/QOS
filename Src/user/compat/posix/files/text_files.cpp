#include "files/text_files.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstring>

namespace qos::posix::text_files {

std::string whole(const char *path)
{
	std::string text;
	const int fd = open(path, O_RDONLY);
	if (fd < 0) {
		return text;
	}
	char block[512];
	for (;;) {
		const auto count = read(fd, block, sizeof(block));
		if (count <= 0) {
			break;
		}
		text.append(block, static_cast<std::size_t>(count));
	}
	close(fd);
	return text;
}

bool copy(const std::string_view text, char *out, const std::size_t size)
{
	if (out == nullptr || text.size() + 1 > size) {
		return false;
	}
	std::memcpy(out, text.data(), text.size());
	out[text.size()] = '\0';
	return true;
}

} // namespace qos::posix::text_files
