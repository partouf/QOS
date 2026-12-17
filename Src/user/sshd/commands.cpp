#include "commands.h"
#include "relay.h"
#include "starting.h"

#include "qos/runtime/programs.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <string_view>
#include <tuple>

extern "C" char **environ;

namespace sshd::commands::detail {

constexpr const char *SHELL = "/bin/sh";
constexpr std::uint32_t NOT_STARTED = 127;

// A pipe to or from the command. This side of it never waits: the client has
// to be looked after too
class Pipe {
public:
	Pipe() = default;
	~Pipe()
	{
		close_end(0);
		close_end(1);
	}
	Pipe(const Pipe &) = delete;
	Pipe &operator=(const Pipe &) = delete;

	bool open()
	{
		if (pipe2(ends_.data(), 0) != 0) {
			ends_ = {-1, -1};
			return false;
		}
		return true;
	}
	int reading() const { return ends_[0]; }
	int writing() const { return ends_[1]; }
	void keep_reading() { keep(0); }
	void keep_writing() { keep(1); }
	void close_writing() { close_end(1); }

private:
	void keep(const std::size_t end)
	{
		close_end(1 - end);
		fcntl(ends_[end], F_SETFL, O_NONBLOCK);
	}
	void close_end(const std::size_t end)
	{
		if (ends_[end] >= 0) {
			close(ends_[end]);
			ends_[end] = -1;
		}
	}

	std::array<int, 2> ends_{-1, -1};	// reading, writing
};

struct Streams {
	Pipe in;
	Pipe out;
	Pipe err;
};

// The command started, its three streams led to the pipes, of which this
// side's ends stay open: 0 or the error. All of it by one thread at a time:
// the other ends take descriptors too, and a program has few.
int start(const std::string &command, Streams &streams, pid_t &program)
{
	const starting::Hold hold;
	if (!streams.in.open() || !streams.out.open() || !streams.err.open()) {
		return errno;
	}
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addchdir(&actions, "/");
	posix_spawn_file_actions_adddup2(&actions, streams.in.reading(), STDIN_FILENO);
	posix_spawn_file_actions_adddup2(&actions, streams.out.writing(), STDOUT_FILENO);
	posix_spawn_file_actions_adddup2(&actions, streams.err.writing(), STDERR_FILENO);
	std::string shell{"sh"};
	std::string option{"-c"};
	std::string text{command};
	char *const arguments[] = {shell.data(), text.empty() ? nullptr : option.data(), text.data(), nullptr};
	const int error = posix_spawn(&program, SHELL, &actions, nullptr, arguments, environ);
	posix_spawn_file_actions_destroy(&actions);
	streams.in.keep_writing();
	streams.out.keep_reading();
	streams.err.keep_reading();
	return error;
}

enum class Moved {
	NOTHING,
	SOME,
	END,	// and nothing comes any more
};

// What the command wrote, to the client
Moved send_output(const ssh_channel channel, const Pipe &pipe, const bool is_error)
{
	char buffer[4096];
	const auto count = read(pipe.reading(), buffer, sizeof(buffer));
	if (count < 0) {
		return errno == EAGAIN ? Moved::NOTHING : Moved::END;
	}
	if (count == 0) {
		return Moved::END;
	}
	return relay::send(channel, {buffer, static_cast<std::size_t>(count)}, is_error) ? Moved::SOME : Moved::END;
}

// What the client sent, to the command; waiting: what didn't fit before
Moved take_input(const ssh_channel channel, Pipe &pipe, std::string &waiting)
{
	if (pipe.writing() < 0) {
		return relay::receive(channel, waiting) ? Moved::SOME : Moved::NOTHING;	// not wanted any more
	}
	const bool has_more = waiting.empty() && relay::receive(channel, waiting);
	if (waiting.empty()) {
		if (ssh_channel_is_eof(channel) != 0) {
			pipe.close_writing();
		}
		return Moved::NOTHING;
	}
	const auto count = write(pipe.writing(), waiting.data(), waiting.size());
	if (count > 0) {
		waiting.erase(0, static_cast<std::size_t>(count));
		return Moved::SOME;
	}
	if (count < 0 && errno != EAGAIN) {	// the command reads no more
		pipe.close_writing();
		waiting.clear();
	}
	return has_more ? Moved::SOME : Moved::NOTHING;
}

} // namespace sshd::commands::detail

namespace sshd::commands {

std::uint32_t run(relay::Client &client, const std::string &command)
{
	const auto channel = client.channel;
	detail::Streams streams;
	pid_t program = 0;
	if (const int error = detail::start(command, streams, program); error != 0) {
		relay::send(channel, std::string{"sshd: can't start bin/sh: "} + strerror(error) + '\n', true);
		return detail::NOT_STARTED;
	}
	relay::Pace pace;
	std::string waiting;
	bool has_out = true;
	bool has_err = true;
	while (has_out || has_err) {	// until nobody can write there any more: the command and what it started ended
		if (!relay::look(client, pace.milliseconds())) {
			static_cast<void>(qos::runtime::end(static_cast<std::uint32_t>(program)));
			break;
		}
		bool has_moved = detail::take_input(channel, streams.in, waiting) == detail::Moved::SOME;
		for (const auto &[pipe, has_more, is_error] : {std::tuple{&streams.out, &has_out, false}, std::tuple{&streams.err, &has_err, true}}) {
			if (*has_more) {
				const auto moved = detail::send_output(channel, *pipe, is_error);
				*has_more = moved != detail::Moved::END;
				has_moved = has_moved || moved == detail::Moved::SOME;
			}
		}
		pace.note(has_moved);
	}
	int status = 0;
	return waitpid(program, &status, 0) == program && WIFEXITED(status) ? static_cast<std::uint32_t>(WEXITSTATUS(status))
		: detail::NOT_STARTED;
}

} // namespace sshd::commands
