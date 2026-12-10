#include "commands.h"

#include "qos/runtime/programs.h"

#include <stdio.h>
#include <time.h>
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
constexpr std::uint32_t RESTS_BETWEEN_LOOKS = 50;	// at the client: twice a second
constexpr std::uint32_t RESTS_AFTER_ENDING = 500;	// 5 seconds for an ended command to go
constexpr std::uint32_t RESTS_FOR_THE_STARTED = 200;	// 2 seconds for what it started

std::int64_t seconds_now()
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}
constexpr std::uint32_t NOT_STARTED = 127;

// path (which the image holds: sshd's group can't make files in etc)
// emptied, then holding text; false if it couldn't be written
bool write_file(const char *path, const std::string_view text)
{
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

// The files emptied: what a command wrote stays no longer than needed
void empty_files()
{
	for (const char *path : {IN, OUT, ERR}) {
		static_cast<void>(truncate(path, 0));
	}
}

} // namespace sshd::commands::detail

namespace sshd::commands {

Result run(const std::string_view command, const std::function<bool()> &is_abandoned)
{
	namespace detail = sshd::commands::detail;
	// each command starts in the root: a cd in the last one (the working
	// directory is the environment group's, sshd's own) doesn't carry over
	static_cast<void>(chdir("/"));
	std::string line{command};
	line += '\n';
	if (!detail::write_file(detail::IN, line) || !detail::write_file(detail::OUT, {}) || !detail::write_file(detail::ERR, {})) {
		detail::empty_files();
		return Result{{}, "sshd: can't write etc/sshd_in, sshd_out or sshd_err (the image makes them, of sshd's group)\n", detail::NOT_STARTED};
	}
	const auto started = qos::runtime::run(detail::SHELL, {}, qos::run::Sharing::ALLOWED,
		{.in = detail::IN_STREAM, .out = detail::OUT_STREAM, .err = detail::ERR_STREAM});
	if (!started) {
		detail::empty_files();
		std::string message{"sshd: can't start bin/sh: "};
		message += qos::runtime::describe(started.error());
		message += '\n';
		return Result{{}, message, detail::NOT_STARTED};
	}
	const auto start = detail::seconds_now();
	std::string_view why_ended;	// set once the command is being ended
	std::uint32_t rests = 0;
	std::uint32_t rests_since_ending = 0;
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING && rests_since_ending < detail::RESTS_AFTER_ENDING) {
		qos::runtime::rest(detail::REST_MICROSECONDS);
		if (why_ended.empty() && ++rests % detail::RESTS_BETWEEN_LOOKS == 0) {
			if (is_abandoned()) {
				why_ended = "the client went away";
			} else if (detail::seconds_now() - start > MAX_SECONDS) {
				why_ended = "it ran longer than 10 minutes";
			}
			if (!why_ended.empty()) {
				static_cast<void>(qos::runtime::end(*started));
			}
		} else if (!why_ended.empty()) {
			++rests_since_ending;	// a program that never calls the kernel doesn't end: given up on
		}
		now = qos::runtime::status(*started);
	}
	Result result{detail::read_file(detail::OUT), detail::read_file(detail::ERR),
		now.status == qos::run::Status::ENDED ? now.exit_code : detail::NOT_STARTED};
	if (!why_ended.empty()) {
		// what sh started ends at its own next call into the kernel, a little
		// later: time for that, so the next command finds its place on the core
		for (std::uint32_t i = 0; i < detail::RESTS_FOR_THE_STARTED; ++i) {
			qos::runtime::rest(detail::REST_MICROSECONDS);
		}
		result.err += "sshd: the command was ended: ";
		result.err += why_ended;
		result.err += now.status == qos::run::Status::RUNNING ? " (it doesn't end: it never calls the kernel)\n" : "\n";
	}
	detail::empty_files();
	return result;
}

} // namespace sshd::commands
