// usertest DIRECTORY [CLOSED OPEN_TO_ALL]: users and groups through libposix: the program's user
// by name, and whose files are and with which mode, in DIRECTORY (the user
// may write there): kept on ext4; on FAT only the x bits, and all are the asker's. For a user with a
// uid above 0. Exits with the number of checks that failed.
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <span>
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

// Modes are gone by on ext4. PRIVATE: a directory of another user's with mode
// 700, with a file "secret"; OPEN: one anybody may change, sticky, with
// another's file "theirs" (644)
void check_refusals(const std::string &own, const std::string &closed, const std::string &open_to_all)
{
	const auto secret = closed + "/secret";
	const auto theirs = open_to_all + "/theirs";
	struct stat status;
	char byte = 'x';
	check("closed: opendir EACCES", opendir(closed.c_str()) == nullptr && errno == EACCES);
	check("closed: stat EACCES", is_refused(stat(secret.c_str(), &status), EACCES));
	check("closed: open EACCES", is_refused(open(secret.c_str(), O_RDONLY), EACCES));
	check("closed: open to make EACCES", is_refused(open((closed + "/new").c_str(), O_CREAT | O_WRONLY, 0644), EACCES));
	check("closed: mkdir EACCES", is_refused(mkdir((closed + "/new").c_str(), 0755), EACCES));
	check("closed: unlink EACCES", is_refused(unlink(secret.c_str()), EACCES));
	check("closed: chdir EACCES", is_refused(chdir(closed.c_str()), EACCES));
	check("closed: access EACCES", is_refused(access(secret.c_str(), F_OK), EACCES));
	check("closed: fs::read", fs::read(secret.substr(1), 0, std::span<char>{&byte, 1}) == fs::FAILED);
	check("closed: fs::write", fs::write(secret.substr(1), 0, std::span<const char>{&byte, 1}) == fs::FAILED);
	check("closed: fs::rename out", !fs::rename(secret.substr(1), own.substr(1) + "/stolen"));
	check("closed: chmod EPERM", chmod(closed.c_str(), 0777) == -1 && errno == EPERM);

	const int reading = open(theirs.c_str(), O_RDONLY);
	check("theirs: read", reading >= 0 && read(reading, &byte, 1) == 1);
	close(reading);
	check("theirs: open to write EACCES", is_refused(open(theirs.c_str(), O_WRONLY), EACCES));
	check("theirs: O_TRUNC EACCES", is_refused(open(theirs.c_str(), O_WRONLY | O_TRUNC), EACCES));
	check("theirs: fs::write", fs::write(theirs.substr(1), 0, std::span<const char>{&byte, 1}) == fs::FAILED);
	check("theirs: fs::truncate", !fs::truncate(theirs.substr(1), 0));
	check("theirs: fs::set_flags", !fs::set_flags(theirs.substr(1), fs::EXECUTABLE));
	check("theirs: sticky, unlink", unlink(theirs.c_str()) == -1);
	check("theirs: sticky, rename away", rename(theirs.c_str(), (open_to_all + "/mine").c_str()) == -1);
	const auto mine = open_to_all + "/mine";
	const int made = open(mine.c_str(), O_CREAT | O_EXCL | O_RDWR, 0444);
	check("own: made with 444, filled", made >= 0 && write(made, "abc", 3) == 3);
	close(made);
	check("own: then not opened to write", is_refused(open(mine.c_str(), O_WRONLY), EACCES));
	check("own: rename over theirs", rename(mine.c_str(), theirs.c_str()) == -1);
	chmod(mine.c_str(), 0);
	check("own: mode 0, not opened", is_refused(open(mine.c_str(), O_RDONLY), EACCES));
	check("own: removed", unlink(mine.c_str()) == 0);

	const auto locked = own + "/usertest.l";
	check("own directory, 500", mkdir(locked.c_str(), 0500) == 0 && is_refused(mkdir((locked + "/a").c_str(), 0755), EACCES));
	check("own directory, 700 again", chmod(locked.c_str(), 0700) == 0 && mkdir((locked + "/a").c_str(), 0755) == 0);
	check("cleaned up", rmdir((locked + "/a").c_str()) == 0 && rmdir(locked.c_str()) == 0);
}

} // namespace usertest::detail

int main(const int count, const char *const *arguments)
{
	namespace detail = usertest::detail;
	if ((count != 2 && count != 4) || arguments[1][0] != '/') {
		qos::runtime::println("usage: usertest /DIRECTORY [/CLOSED /OPEN_TO_ALL]");
		return 2;
	}
	detail::check_names();
	detail::check_files(arguments[1]);
	if (count == 4) {
		detail::check_refusals(arguments[1], arguments[2], arguments[3]);
	}
	const bool may_change = qos::runtime::clearance() <= 4;
	detail::check("access: etc/passwd by clearance", may_change || detail::is_refused(access("/etc/passwd", W_OK), EACCES));
	struct stat status;
	detail::check("etc/passwd is root's", may_change || (stat("/etc/passwd", &status) == 0 && status.st_uid == 0));
	qos::runtime::println("usertest: {} failed", detail::failures);
	return detail::failures;
}
