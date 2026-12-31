// clang++ and ranlib of the package clang (sysroot.sh gives NAME): starts
// PROGRAM beside it with FIRST_ARGUMENT before its own (clang
// --driver-mode=g++, ar s). Elsewhere both are links and the program sees
// the name it was started by; QOS gives a program started through a link the
// name of the file behind it, and a copy of clang would be another 100MB. A
// program, not a script: make starts it directly.
#include <errno.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

extern char **environ;

namespace {

// args as a response file (@file) in the working directory, as clang writes
// them for more arguments than a program can have
bool write_response(const std::string &path, const std::vector<std::string> &args)
{
	FILE *const file = fopen(path.c_str(), "w");
	if (file == nullptr) {
		return false;
	}
	for (const auto &arg : args) {
		fputc('"', file);
		for (const char c : arg) {
			if (c == '"' || c == '\\') {
				fputc('\\', file);
			}
			fputc(c, file);
		}
		fputs("\"\n", file);
	}
	return fclose(file) == 0;
}

int start(const std::string &program, const std::vector<std::string> &args, pid_t &child)
{
	std::vector<char *> argv{const_cast<char *>(program.c_str())};
	for (const auto &arg : args) {
		argv.push_back(const_cast<char *>(arg.c_str()));
	}
	argv.push_back(nullptr);
	return posix_spawn(&child, program.c_str(), nullptr, nullptr, argv.data(), environ);
}

} // namespace

int main(const int argc, char **argv)
{
	char self[PATH_MAX];
	const auto length = readlink("/proc/self/exe", self, sizeof(self));
	std::string program{self, length > 0 ? static_cast<std::size_t>(length) : 0};
	program.erase(program.rfind('/') + 1).append(PROGRAM);

	std::vector<std::string> args{FIRST_ARGUMENT};
	args.insert(args.end(), argv + 1, argv + argc);
	pid_t child = 0;
	std::string response;
	int error = start(program, args, child);
	if (error == E2BIG) {
		response = NAME "-" + std::to_string(getpid()) + ".txt";
		const std::vector<std::string> rest{args.begin() + 1, args.end()};
		error = write_response(response, rest) ? start(program, {args[0], "@" + response}, child) : errno;
	}
	int status = 1 << 8;
	if (error != 0) {
		fprintf(stderr, NAME ": %s: %s\n", program.c_str(), strerror(error));
	} else {
		waitpid(child, &status, 0);
	}
	if (!response.empty()) {
		unlink(response.c_str());
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
