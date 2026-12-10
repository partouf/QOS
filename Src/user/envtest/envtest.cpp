// envtest: the environment and the working directory through POSIX, on
// the environment group (module userenv, libposix's environment.cpp and
// working_directory.cpp). Sets, reads, overwrites and removes variables
// (getenv, setenv, unsetenv, putenv, environ; keys case-insensitive),
// changes into etc and opens motd.txt by a relative path, checks chdir's
// errors and realpath, then starts itself as "envtest child": the child
// must see the parent's variables and working directory, and its own
// setenv and chdir must reach the parent. Back at "/" at the end. Exits
// with the number of checks that failed.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <string_view>

extern "C" char **environ;

namespace envtest::detail {

using namespace std::literals;

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

std::string_view value_of(const char *name)
{
	const char *value = getenv(name);
	return value != nullptr ? std::string_view{value} : "(unset)"sv;
}

std::string cwd()
{
	char buffer[PATH_MAX];
	return getcwd(buffer, sizeof buffer) != nullptr ? std::string{buffer} : std::string{"(none)"};
}

bool is_in_environ(const std::string_view entry)
{
	for (char **at = environ; at != nullptr && *at != nullptr; ++at) {
		if (*at == entry) {
			return true;
		}
	}
	return false;
}

int child()
{
	check("child: parent's variable", value_of("ENVTEST_PARENT") == "from parent"sv);
	check("child: parent's working directory", cwd() == "/etc");
	check("child: setenv", setenv("ENVTEST_CHILD", "from child", 1) == 0);
	check("child: chdir /bin", chdir("/bin") == 0);
	return failures;
}

int parent()
{
	check("setenv", setenv("EnvTest_Name", "one", 1) == 0);
	check("getenv, other case", value_of("ENVTEST_NAME") == "one"sv);
	check("setenv without overwrite keeps", setenv("ENVTEST_NAME", "two", 0) == 0 && value_of("envtest_name") == "one"sv);
	check("setenv overwrites, keeps the spelling", setenv("ENVTEST_NAME", "two", 1) == 0 && is_in_environ("EnvTest_Name=two"));
	check("putenv", putenv(const_cast<char *>("ENVTEST_PUT=yes")) == 0 && value_of("ENVTEST_PUT") == "yes"sv);
	check("unsetenv", unsetenv("envtest_put") == 0 && getenv("ENVTEST_PUT") == nullptr);
	errno = 0;
	check("setenv refuses a name with '='", setenv("A=B", "x", 1) == -1 && errno == EINVAL);

	check("getcwd at the start", cwd() == "/");
	check("chdir etc", chdir("etc") == 0 && cwd() == "/etc");
	FILE *motd = fopen("motd.txt", "r");
	check("fopen by a relative path", motd != nullptr);
	if (motd != nullptr) {
		fclose(motd);
	}
	char resolved[PATH_MAX];
	check("realpath", realpath("./../etc/./motd.txt", resolved) != nullptr && resolved == "/etc/motd.txt"sv);
	errno = 0;
	check("chdir into a file: ENOTDIR", chdir("motd.txt") == -1 && errno == ENOTDIR);
	errno = 0;
	check("chdir to nothing: ENOENT", chdir("none") == -1 && errno == ENOENT && cwd() == "/etc");

	check("setenv for the child", setenv("ENVTEST_PARENT", "from parent", 1) == 0);
	const auto started = qos::runtime::run(qos::runtime::program_name(), {"child"sv}, qos::run::Sharing::ALLOWED);
	check("child started", started.has_value());
	if (started) {
		auto status = qos::runtime::status(*started);
		while (status.status == qos::run::Status::RUNNING) {
			qos::runtime::rest(10000);
			status = qos::runtime::status(*started);
		}
		check("child passed", status.status == qos::run::Status::ENDED && status.exit_code == 0);
	}
	check("the child's setenv reached the parent", value_of("ENVTEST_CHILD") == "from child"sv);
	check("the child's chdir reached the parent", cwd() == "/bin");

	check("chdir .. to the root", chdir("..") == 0 && chdir("..") == 0 && cwd() == "/");
	for (const char *name : {"EnvTest_Name", "ENVTEST_PARENT", "ENVTEST_CHILD"}) {
		unsetenv(name);
	}
	return failures;
}

} // namespace envtest::detail

int main()
{
	return qos::runtime::arguments()[0] == "child" ? envtest::detail::child() : envtest::detail::parent();
}
