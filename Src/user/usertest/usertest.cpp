// usertest DIRECTORY: users and groups through libposix: the program's user
// by name, and whose files are and with which mode, in DIRECTORY (the user
// may write there): kept on ext4; on FAT only the x bits, and all are the asker's. For a user with a
// uid above 0. Exits with the number of checks that failed.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <string_view>

extern "C" int getlogin_r(char *name, size_t size);	// <unistd.h> has it only with _POSIX_THREAD_SAFE_FUNCTIONS

namespace usertest::detail {

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass" : "FAIL", name);
	failures += passed ? 0 : 1;
}

bool has(const std::string &path, const uid_t user, const gid_t group, const mode_t mode)
{
	struct stat status;
	return lstat(path.c_str(), &status) == 0 && status.st_uid == user && status.st_gid == group && (status.st_mode & 07777) == mode;
}

bool is_refused(const int result, const int error)
{
	return result == -1 && errno == error;
}

void check_names()
{
	const auto *user = getpwuid(getuid());
	check("getpwuid finds the user", user != nullptr && user->pw_uid == getuid() && user->pw_gid == getgid());
	const std::string name = user != nullptr ? user->pw_name : "";
	const auto *login = getlogin();
	check("getlogin gives its name", login != nullptr && !name.empty() && name == login);
	char small[1];
	check("getlogin_r: ERANGE", getlogin_r(small, sizeof small) == ERANGE);
	user = getpwnam(name.c_str());
	check("getpwnam finds it", user != nullptr && user->pw_uid == getuid());
	check("getpwnam: nobody of another name", getpwnam("no-such-user") == nullptr);
	const auto *group = getgrgid(getgid());
	const std::string group_name = group != nullptr ? group->gr_name : "";
	group = getgrnam(group_name.c_str());
	check("getgrgid and getgrnam find its group", group != nullptr && group->gr_gid == getgid());
}

void check_files(const std::string &directory)
{
	fs::Ownership ownership;
	const bool are_kept = fs::ownership(directory.substr(1), ownership);
	qos::runtime::println("owners and modes are {}kept in {}", are_kept ? "" : "not ", directory);
	const auto user = getuid();
	const auto group = getgid();
	const auto mode = [are_kept](const mode_t kept, const mode_t else_shown) { return are_kept ? kept : else_shown; };
	const auto file = directory + "/usertest.f";
	const auto made = directory + "/usertest.d";
	unlink(file.c_str());
	rmdir(made.c_str());

	umask(027);
	const int descriptor = open(file.c_str(), O_CREAT | O_RDWR, 0666);
	check("open makes the user's file, less umask", descriptor >= 0 && has(file, user, group, mode(0640, 0644)));
	check("mkdir too", mkdir(made.c_str(), 0777) == 0 && has(made, user, group, mode(0750, 0755)));
	check("chmod", chmod(file.c_str(), 0600) == 0 && has(file, user, group, mode(0600, 0644)));
	check("fchmod", fchmod(descriptor, 0711) == 0 && has(file, user, group, mode(0711, 0755)));
	check("chmod of a directory", chmod(made.c_str(), 01700) == 0 && has(made, user, group, mode(01700, 0755)));
	check("chown to the user itself", chown(file.c_str(), getuid(), getgid()) == 0 && has(file, user, group, mode(0711, 0755)));
	check("lchown and fchown, nothing changed", lchown(file.c_str(), -1, -1) == 0 && fchown(descriptor, -1, -1) == 0);
	const int given_away = chown(file.c_str(), 0, 0);
	check("chown to root", are_kept ? is_refused(given_away, EPERM) : given_away == 0);
	check("chown of nothing: ENOENT", is_refused(chown((file + "x").c_str(), getuid(), getgid()), ENOENT));
	check("access: may be written", access(file.c_str(), W_OK) == 0);
	close(descriptor);
	check("both removed", unlink(file.c_str()) == 0 && rmdir(made.c_str()) == 0);
}

} // namespace usertest::detail

int main(const int count, const char *const *arguments)
{
	namespace detail = usertest::detail;
	if (count != 2 || arguments[1][0] != '/') {
		qos::runtime::println("usage: usertest /DIRECTORY");
		return 2;
	}
	detail::check_names();
	detail::check_files(arguments[1]);
	const bool may_change = qos::runtime::clearance() <= 4;
	detail::check("access: etc/passwd by clearance", may_change || detail::is_refused(access("/etc/passwd", W_OK), EACCES));
	struct stat status;
	detail::check("etc/passwd is root's", may_change || (stat("/etc/passwd", &status) == 0 && status.st_uid == 0));
	qos::runtime::println("usertest: {} failed", detail::failures);
	return detail::failures;
}
