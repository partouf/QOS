#include "commands.h"

#include "qos/runtime/programs.h"

#include <stdio.h>
#include <unistd.h>

#include <string>

namespace sshd::commands::detail {

constexpr std::string_view SHELL = "bin/sh";
// Absolute for libposix (the working directory is the environment
// group's, which commands change); as QOS takes them (from the root) for
// the streams of RUN
constexpr const char *IN = "/etc/sshd_in";
constexpr const char *OUT = "/etc/sshd_out";
constexpr const char *ERR = "/etc/sshd_err";
constexpr std::string_view IN_STREAM = "etc/sshd_in";
constexpr std::string_view OUT_STREAM = "etc/sshd_out";
constexpr std::string_view ERR_STREAM = "etc/sshd_err";
constexpr std::uint32_t REST_MICROSECONDS = 10000;	// between two looks at sh
constexpr std::uint32_t NOT_STARTED = 127;

// path made anew, holding text; false if it couldn't be written
bool write_file(const char *path, const std::string_view text)
{
	unlink(path);	// a file never shrinks (fs can't truncate): a new one
	FILE *file = fopen(path, "w");
	if (file == nullptr) {
		return false;
	}
	const bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
	return fclose(file) == 0 && written;
}

std::string read_file(const char *path)
{
	std::string text;
	FILE *file = fopen(path, "r");
	if (file == nullptr) {
		return text;
	}
	char buffer[4096];
	for (std::size_t got; (got = fread(buffer, 1, sizeof buffer, file)) != 0;) {
		text.append(buffer, got);
	}
	fclose(file);
	return text;
}

void remove_files()
{
	for (const char *path : {IN, OUT, ERR}) {
		unlink(path);
	}
}

} // namespace sshd::commands::detail

namespace sshd::commands {

Result run(const std::string_view command)
{
	namespace detail = sshd::commands::detail;
	// each command starts in the root: a cd in the last one (the working
	// directory is the environment group's, sshd's own) doesn't carry over
	static_cast<void>(chdir("/"));
	std::string line{command};
	line += '\n';
	if (!detail::write_file(detail::IN, line) || !detail::write_file(detail::OUT, {}) || !detail::write_file(detail::ERR, {})) {
		detail::remove_files();
		return Result{{}, "sshd: can't make the files for the command\n", detail::NOT_STARTED};
	}
	const auto started = qos::runtime::run(detail::SHELL, {}, qos::run::Sharing::ALLOWED,
		{.in = detail::IN_STREAM, .out = detail::OUT_STREAM, .err = detail::ERR_STREAM});
	if (!started) {
		detail::remove_files();
		std::string message{"sshd: can't start bin/sh: "};
		message += qos::runtime::describe(started.error());
		message += '\n';
		return Result{{}, message, detail::NOT_STARTED};
	}
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(detail::REST_MICROSECONDS);
		now = qos::runtime::status(*started);
	}
	Result result{detail::read_file(detail::OUT), detail::read_file(detail::ERR),
		now.status == qos::run::Status::ENDED ? now.exit_code : detail::NOT_STARTED};
	detail::remove_files();
	return result;
}

} // namespace sshd::commands
