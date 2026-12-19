// The system's names for user programs (qos/runtime/system.h)
#include "qos/runtime/system.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace qos::runtime::system::detail {

constexpr std::string_view HOSTNAME_PATH = "etc/hostname";
constexpr std::string_view DEFAULT_HOSTNAME = "qos";
constexpr std::size_t MAX_HOSTNAME = 255;
constexpr std::uint32_t READ_MAX = 512;	// the first line is all that counts

// The first line of the file at path (at most READ_MAX bytes read); nullopt
// if there is no such file or it can't be read
std::optional<std::string> first_line(const std::string_view path)
{
	std::string text(READ_MAX, '\0');
	const auto got = fs::read(path, 0, text);
	if (got == fs::NO_SIZE) {
		return std::nullopt;
	}
	text.resize(got);
	text.resize(std::min(text.find('\n'), text.size()));
	return text;
}

// etc/hostname's first line, spaces and tabs around it dropped;
// DEFAULT_HOSTNAME if there is no etc/hostname, or that line is empty or
// too long
std::string host_name()
{
	const auto line = first_line(HOSTNAME_PATH);
	if (!line) {
		return std::string{DEFAULT_HOSTNAME};
	}
	std::string_view name{*line};
	if (!name.empty() && name.back() == '\r') {
		name.remove_suffix(1);
	}
	const auto first = name.find_first_not_of(" \t");
	const auto last = name.find_last_not_of(" \t");
	name = first == std::string_view::npos ? std::string_view{} : name.substr(first, last - first + 1);
	return std::string{name.empty() || name.size() > MAX_HOSTNAME ? DEFAULT_HOSTNAME : name};
}

} // namespace qos::runtime::system::detail

namespace qos::runtime::system {

Names names()
{
	// the program's own width is the system's: each image runs only its own
#if defined(__x86_64__)
	return {"QOS", detail::host_name(), "0", "QOS", "x86_64"};
#else
	return {"QOS", detail::host_name(), "0", "QOS", "i686"};
#endif
}

} // namespace qos::runtime::system
