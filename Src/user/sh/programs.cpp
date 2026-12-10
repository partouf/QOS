#include "programs.h"
#include "status.h"

#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>

namespace sh::programs::detail {

constexpr std::uint32_t REST_MICROSECONDS = 10000;	// between two looks at the program

// path from the working directory as QOS runs it (from the root, without a
// leading '/'); nullopt (errno set) if there is no such file
std::optional<std::string> resolved(const std::string_view path)
{
	const std::string name{path};
	char result[PATH_MAX];
	if (realpath(name.c_str(), result) == nullptr) {
		return std::nullopt;
	}
	return std::string{result + 1};
}

// Whether path is a file that may be run (fs::EXECUTABLE: stat's x bits)
bool is_executable(const std::string &path)
{
	struct stat status;
	return stat(path.c_str(), &status) == 0 && S_ISREG(status.st_mode) && (status.st_mode & S_IXUSR) != 0;
}

// name in the first directory of $PATH that has it as an executable file
std::optional<std::string> search_path(const std::string_view name)
{
	const char *variable = getenv("PATH");
	if (variable == nullptr) {
		return std::nullopt;
	}
	const std::string_view directories{variable};
	std::size_t at = 0;
	while (at <= directories.size()) {
		const auto colon = directories.find(':', at);
		const auto end = colon == std::string_view::npos ? directories.size() : colon;
		const auto directory = directories.substr(at, end - at);
		std::string candidate{directory.empty() ? "." : directory};
		candidate += '/';
		candidate += name;
		if (is_executable(candidate)) {
			return resolved(candidate);
		}
		at = end + 1;
	}
	return std::nullopt;
}

} // namespace sh::programs::detail

namespace sh::programs {

std::optional<std::string> find(const std::string_view command)
{
	if (command.find('/') == std::string_view::npos) {
		auto found = detail::search_path(command);
		if (!found) {
			errno = ENOENT;
		}
		return found;
	}
	const std::string name{command};
	if (!detail::is_executable(name)) {
		errno = access(name.c_str(), F_OK) == 0 ? EACCES : ENOENT;
		return std::nullopt;
	}
	return detail::resolved(command);
}

std::optional<std::string> path(const std::string_view command)
{
	auto found = find(command);
	if (!found) {
		if (command.find('/') == std::string_view::npos) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: command not found", command);
		} else {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", command, strerror(errno));
		}
	}
	return found;
}

std::uint32_t run(const std::string_view path, const std::span<const std::string_view> arguments)
{
	const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ONLY);
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: {}", path, qos::runtime::describe(started.error()));
		status::set(started.error() == qos::run::Result::NO_FILE ? status::NOT_FOUND : status::NOT_EXECUTABLE);
		return status::last();
	}
	status::started(*started);
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(detail::REST_MICROSECONDS);
		now = qos::runtime::status(*started);
	}
	if (now.status == qos::run::Status::ENDED) {
		status::ended(now.exit_code);
		if (now.exit_code != 0) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: exit code {}", path, now.exit_code);
		}
	}
	return status::last();
}

} // namespace sh::programs
