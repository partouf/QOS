#include "programs.h"
#include "status.h"
#include "timing.h"

#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <utility>

namespace sh::programs::detail {

// Between two looks at the programs, in microseconds
std::uint32_t rest_time()
{
	constexpr std::uint32_t USUAL = 10000;
	constexpr std::uint32_t TIMING = 500;	// what is added to the time
	return timing::is_timing() ? TIMING : USUAL;
}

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

// Where one program's streams lead, as RUN takes it; empty: the shell's
struct Places {
	std::string in;
	std::string out;
	std::string err;
};

// The file of a redirection made ready into place: one to read must be
// there, one to write is made, or emptied unless it is appended to. False,
// with a message, if it can't be used.
bool prepare(const words::Redirection &redirection, const bool is_read, std::string &place)
{
	if (redirection.path.empty()) {
		return true;
	}
	const auto refuse = [&redirection](const std::string_view why) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", redirection.path, why);
		return false;
	};
	const int file = is_read ? open(redirection.path.c_str(), O_RDONLY)
		: open(redirection.path.c_str(), O_WRONLY | O_CREAT | (redirection.append ? 0 : O_TRUNC), 0644);
	if (file < 0) {
		return refuse(strerror(errno));
	}
	close(file);
	const auto path = resolved(redirection.path);
	if (!path) {
		return refuse(strerror(errno));
	}
	for (const std::string_view own : {"tmp/", "dev/", "proc/"}) {
		if (path->starts_with(own)) {
			return refuse("each program has its own there");
		}
	}
	place = *path;
	return true;
}

// Streams of fs between the programs of a pipeline: their names go when
// the programs are started, each then ends with the programs at its ends
class Between {
public:
	Between() = default;
	Between(const Between &) = delete;
	Between &operator=(const Between &) = delete;
	~Between()
	{
		for (const auto &path : paths_) {
			fs::remove(path);
		}
	}
	// A new one's path; empty if there is no room
	std::string make()
	{
		static std::uint32_t made = 0;
		auto path = std::string{fs::STREAMS} + '/' + std::to_string(getpid()) + '-' + std::to_string(++made);
		if (!fs::create(path)) {
			return {};
		}
		return paths_.emplace_back(std::move(path));
	}

private:
	std::vector<std::string> paths_;
};

// The program at path started; a Linux program, as QKernel says it is, by
// bin/linux: its full path, then its arguments. Its number; nullopt, with a
// message, if it can't be started (why: the status for that).
std::optional<std::uint32_t> start(const std::string_view path, const std::span<const std::string_view> arguments,
	const qos::runtime::Streams &streams, std::uint32_t &why)
{
	constexpr std::string_view LINUX = "bin/linux";
	auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ONLY, streams);
	auto refused = path;
	if (!started && started.error() == qos::run::Result::LINUX_PROGRAM) {
		const auto full_path = '/' + std::string{path};
		std::vector<std::string_view> for_linux{full_path};
		for_linux.insert(for_linux.end(), arguments.begin(), arguments.end());
		started = qos::runtime::run(LINUX, for_linux, qos::run::Sharing::ONLY, streams);
		refused = LINUX;
	}
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: {}", refused, qos::runtime::describe(started.error()));
		why = started.error() == qos::run::Result::NO_FILE ? status::NOT_FOUND : status::NOT_EXECUTABLE;
		return std::nullopt;
	}
	return *started;
}

struct Started {
	std::uint32_t program;
	bool has_ended;
	std::uint32_t exit_code;
};

// Until all of them ended
void wait_for(std::vector<Started> &programs)
{
	for (;;) {
		bool all = true;
		for (auto &one : programs) {
			if (one.has_ended) {
				continue;
			}
			const auto now = qos::runtime::status(one.program);
			one.has_ended = now.status != qos::run::Status::RUNNING;
			one.exit_code = now.exit_code;
			if (one.has_ended) {
				timing::count(one.program);
			}
			all = all && one.has_ended;
		}
		if (all) {
			return;
		}
		qos::runtime::rest(rest_time());
	}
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
	std::uint32_t why = status::SUCCESS;
	const auto started = detail::start(path, arguments, {}, why);
	if (!started) {
		status::set(why);
		return status::last();
	}
	status::started(*started);
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(detail::rest_time());
		now = qos::runtime::status(*started);
	}
	timing::count(*started);
	if (now.status == qos::run::Status::ENDED) {
		status::ended(now.exit_code);
		if (now.exit_code != 0) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: exit code {}", path, now.exit_code);
		}
	}
	return status::last();
}

void run(const std::span<const Part> pipeline)
{
	std::vector<detail::Places> places(pipeline.size());
	for (std::size_t i = 0; i < pipeline.size(); ++i) {
		if (!detail::prepare(*pipeline[i].in, true, places[i].in) || !detail::prepare(*pipeline[i].out, false, places[i].out)
			|| !detail::prepare(*pipeline[i].err, false, places[i].err)) {
			status::set(status::FAILURE);
			return;
		}
	}
	if (pipeline.front().path.empty()) {
		status::set(status::SUCCESS);
		return;
	}
	std::vector<detail::Started> started;
	std::uint32_t not_started = status::SUCCESS;
	{
		detail::Between between;
		for (std::size_t i = 0; i + 1 < pipeline.size(); ++i) {
			const auto stream = between.make();
			if (stream.empty()) {
				qos::runtime::println(qos::runtime::stream::err(), "sh: no room for another pipe");
				status::set(status::FAILURE);
				return;
			}
			if (places[i].out.empty()) {
				places[i].out = stream;
			}
			if (places[i + 1].in.empty()) {
				places[i + 1].in = stream;
			}
		}
		for (std::size_t i = 0; i < pipeline.size() && not_started == status::SUCCESS; ++i) {
			const auto &part = pipeline[i];
			// append: what isn't to be kept is gone already
			const auto program = detail::start(part.path, part.arguments,
				{.in = places[i].in, .out = places[i].out, .err = places[i].err, .append = true}, not_started);
			if (program) {
				started.push_back({*program, false, 0});
			}
		}
	}
	detail::wait_for(started);
	if (not_started != status::SUCCESS) {
		status::set(not_started);
		return;
	}
	const auto code = started.back().exit_code;
	status::set(code);
	if (code != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: exit code {}", pipeline.back().path, code);
	}
}

} // namespace sh::programs
