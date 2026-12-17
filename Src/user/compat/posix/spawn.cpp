// posix_spawn and posix_spawnp (<spawn.h>), on the system call RUN
// (qos/runtime/programs.h). The file actions are worked out here, on a
// list of what the new program's descriptors would lead to; then RUN gets
// the three QOS gives a program, its standard streams. Each can be
//   - this program's own, at the same number (or the same terminal),
//   - a file from its start (an output also from its end, or appending),
//   - /dev/null, also for a descriptor that is closed,
//   - a pipe's end (pipes.h).
// Anything else is ENOTSUP before anything is started: other devices,
// sockets, /tmp (each program has its own), one file for both outputs (RUN
// would give each a position of its own), and a file action that leaves the
// program a descriptor from 3 on. The descriptors from 3 on this program
// just has open don't go along, as if they were all close-on-exec.
//
// The environment and the working directory are the new program's own, as
// POSIX has it (userenv::offer), not shared as after RUN alone.
// Attributes: a program on QOS starts with nothing ignored or masked and is
// its own process group, so those flags ask for what is there anyway, or
// (another group, scheduling) are ENOTSUP. argv[0] is always the path.
#include "children.h"
#include "console.h"
#include "descriptors.h"
#include "files.h"
#include "paths.h"
#include "pipes.h"
#include "waiting.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// <spawn.h> names these two; a posix_spawnattr_t is a pointer to one
struct __posix_spawnattr {
	short flags;
	pid_t group;
	sched_param scheduling;
	int policy;
	sigset_t defaults;
	sigset_t mask;
};

namespace qos::posix::spawn::detail {

enum class Kind {
	OPEN,
	DUPLICATE,
	CLOSE,
	CHANGE_DIRECTORY,
};

struct Action {
	Kind kind;
	int fd;			// OPEN, CLOSE; DUPLICATE: from
	int target;		// DUPLICATE
	std::string path;	// OPEN, CHANGE_DIRECTORY
	int flags;		// OPEN
	mode_t mode;
};

} // namespace qos::posix::spawn::detail

struct __posix_spawn_file_actions {
	std::vector<qos::posix::spawn::detail::Action> list;
};

namespace qos::posix::spawn::detail {

using descriptors::OpenFile;

constexpr std::uint32_t REST_MICROSECONDS = 100;

constinit std::uint32_t lock = 0;	// one at a time: userenv::offer is for the next program started

// What the new program's descriptors lead to: this program's open files
struct Table {
	std::array<OpenFile, descriptors::DESCRIPTOR_COUNT> leads_to;
	std::array<bool, descriptors::DESCRIPTOR_COUNT> is_made;	// by a file action
	std::string directory;	// CHANGE_DIRECTORY's, "" if none
	std::vector<int> opened;	// descriptors of this program's for OPEN, closed again at the end

	Table()
	{
		for (int fd = 0; fd < descriptors::DESCRIPTOR_COUNT; ++fd) {
			leads_to[static_cast<std::size_t>(fd)] = descriptors::open_file_of(fd);
		}
		is_made.fill(false);
	}
	~Table()
	{
		for (const int fd : opened) {
			close(fd);
		}
	}
	Table(const Table &) = delete;
	Table &operator=(const Table &) = delete;

	static bool is_valid(const int fd) { return fd >= 0 && fd < descriptors::DESCRIPTOR_COUNT; }
	void set(const int fd, const OpenFile file)
	{
		leads_to[static_cast<std::size_t>(fd)] = file;
		is_made[static_cast<std::size_t>(fd)] = file != OpenFile::NONE;
	}
	OpenFile of(const int fd) const { return is_valid(fd) ? leads_to[static_cast<std::size_t>(fd)] : OpenFile::NONE; }
	// path as the new program means it, after CHANGE_DIRECTORY
	std::string in_directory(const std::string_view path) const
	{
		return directory.empty() || path.starts_with('/') ? std::string{path} : directory + '/' + std::string{path};
	}
};

// The errors below are errno values, 0 for none, as posix_spawn returns them

int carry_out(const Action &action, Table &table)
{
	switch (action.kind) {
	case Kind::OPEN: {
		const int fd = open(table.in_directory(action.path).c_str(), action.flags, action.mode);
		if (fd < 0) {
			return errno;
		}
		table.opened.push_back(fd);
		table.set(action.fd, descriptors::open_file_of(fd));
		return 0;
	}
	case Kind::DUPLICATE:
		if (table.of(action.fd) == OpenFile::NONE) {
			return EBADF;
		}
		if (action.fd != action.target) {
			table.set(action.target, table.of(action.fd));
		}
		return 0;
	case Kind::CLOSE:
		table.set(action.fd, OpenFile::NONE);	// one that isn't open: no error, as glibc
		return 0;
	case Kind::CHANGE_DIRECTORY: {
		const auto directory = table.in_directory(action.path);
		struct stat status;
		if (stat(directory.c_str(), &status) != 0) {
			return errno;
		}
		if (!S_ISDIR(status.st_mode)) {
			return ENOTDIR;
		}
		table.directory = '/' + paths::fs_path(directory);
		return 0;
	}
	}
	return EINVAL;
}

// Where an output file is written from: RUN has one answer for both outputs
enum class Start {
	ANY,	// an empty file
	BEGINNING,
	END,
};

// What RUN gets: a path for each standard stream, "" for the caller's
struct Places {
	std::array<std::string, channels::COUNT> paths;
	std::vector<OpenFile> pipes;	// the ends among them
	Start outputs = Start::ANY;
};

// The new program's standard stream fd led to a file
int place_file(const int fd, const OpenFile file, Places &places)
{
	const auto place = files::place_of(file);
	if (place.is_device) {
		if (place.path != channels::NULL_DEVICE) {
			return ENOTSUP;
		}
		places.paths[static_cast<std::size_t>(fd)] = channels::NULL_DEVICE;
		return 0;
	}
	if (place.path.starts_with("tmp/") || place.path.starts_with("proc/")) {
		return ENOTSUP;	// this program's own: not there for the other
	}
	if (fd == STDIN_FILENO) {
		if (place.position != 0) {
			return ENOTSUP;
		}
	} else {
		const auto size = fs::size(place.path);
		const auto start = size == 0 ? Start::ANY : place.is_appending || place.position == size ? Start::END : Start::BEGINNING;
		if ((start == Start::BEGINNING && place.position != 0)
			|| (start != Start::ANY && places.outputs != Start::ANY && start != places.outputs)) {
			return ENOTSUP;
		}
		if (fd == STDERR_FILENO && places.paths[STDOUT_FILENO] == place.path) {
			return ENOTSUP;
		}
		places.outputs = start == Start::ANY ? places.outputs : start;
	}
	places.paths[static_cast<std::size_t>(fd)] = place.path;
	return 0;
}

int place_stream(const int fd, const OpenFile file, Places &places)
{
	const auto *operations = descriptors::operations_of(file);
	if (operations == nullptr) {	// closed: nothing to read, and what is written goes nowhere
		places.paths[static_cast<std::size_t>(fd)] = channels::NULL_DEVICE;
		return 0;
	}
	if (operations == &files::STANDARD_OPERATIONS) {
		const auto own = static_cast<channels::Channel>(descriptors::index_of(file));
		const auto wanted = static_cast<channels::Channel>(fd);
		const auto terminal = channels::terminal_of(own);
		return own == wanted || (terminal != channels::NOT_A_TERMINAL && terminal == channels::terminal_of(wanted)) ? 0 : ENOTSUP;
	}
	if (operations == &files::FILE_OPERATIONS) {
		return place_file(fd, file, places);
	}
	const bool is_input = fd == STDIN_FILENO;
	if (operations == (is_input ? &pipes::READ_END_OPERATIONS : &pipes::WRITE_END_OPERATIONS)) {
		auto path = pipes::share(file);
		if (path.empty()) {
			return EAGAIN;
		}
		places.pipes.push_back(file);
		places.paths[static_cast<std::size_t>(fd)] = std::move(path);
		return 0;
	}
	return ENOTSUP;
}

int error_of(const run::Result result)
{
	switch (result) {
	case run::Result::STARTED: return 0;
	case run::Result::INVALID: return EINVAL;
	case run::Result::NO_FILE: return ENOENT;
	case run::Result::NOT_EXECUTABLE: return EACCES;
	case run::Result::ARGUMENTS_TOO_BIG: return E2BIG;
	case run::Result::READ_FAILED: return EIO;
	case run::Result::NO_LIBRARY: return ENOENT;
	case run::Result::NO_MEMORY: return ENOMEM;
	case run::Result::NO_CORE:
	case run::Result::LIST_FULL:
	case run::Result::OVER_LIMIT: return EAGAIN;
	case run::Result::STREAMS: return EMFILE;
	case run::Result::NOT_A_PROGRAM:
	case run::Result::UNRESOLVED_IMPORT:
	case run::Result::NOT_FOR_QOS:
	case run::Result::OTHER_SYSTEM_CALLS:
	case run::Result::LINUX_PROGRAM:
	case run::Result::OTHER_PROCESSOR: return ENOEXEC;
	}
	return EINVAL;
}

// Started with this environment (null: an empty one), directory and
// streams: its number, or the error
int start(const std::string_view program, const std::span<const std::string_view> arguments, char *const environment[],
	const std::string_view directory, const Places &places, std::uint32_t &number)
{
	std::string variables;
	for (auto *entry = environment; entry != nullptr && *entry != nullptr; ++entry) {
		const std::string_view variable{*entry};
		if (variable.find('=') != std::string_view::npos) {
			variables += variable;
			variables += '\0';
		}
	}
	const waiting::Hold hold{lock};
	if (!userenv::offer(variables, directory)) {
		return E2BIG;
	}
	const auto started = qos::runtime::run(program, arguments, run::Sharing::ALLOWED,
		{.in = places.paths[0], .out = places.paths[1], .err = places.paths[2], .append = places.outputs == Start::END});
	if (!started) {
		userenv::withdraw();
		return error_of(started.error());
	}
	number = *started;
	while (userenv::is_offered()) {	// its runtime takes it first thing
		if (qos::runtime::status(number).status != run::Status::RUNNING) {
			userenv::withdraw();
			break;
		}
		qos::runtime::rest(REST_MICROSECONDS);
	}
	return 0;
}

// What the attributes ask for that QOS can't give
int check(const __posix_spawnattr &attributes)
{
	if ((attributes.flags & (POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER)) != 0) {
		return ENOTSUP;
	}
	return (attributes.flags & POSIX_SPAWN_SETPGROUP) != 0 && attributes.group != 0 ? ENOTSUP : 0;
}

int spawn(pid_t *pid, const std::string_view path, const posix_spawn_file_actions_t *actions, const posix_spawnattr_t *attributes,
	char *const argv[], char *const environment[])
{
	if (attributes != nullptr && *attributes != nullptr) {
		if (const int error = check(**attributes); error != 0) {
			return error;
		}
	}
	Table table;
	if (actions != nullptr && *actions != nullptr) {
		for (const auto &action : (*actions)->list) {
			if (const int error = carry_out(action, table); error != 0) {
				return error;
			}
		}
	}
	for (int fd = descriptors::STANDARD_COUNT; fd < descriptors::DESCRIPTOR_COUNT; ++fd) {
		if (table.is_made[static_cast<std::size_t>(fd)]) {
			return ENOTSUP;
		}
	}
	if (path.empty()) {
		return ENOENT;
	}
	const auto followed = paths::follow(table.in_directory(path));
	if (!followed) {
		return ELOOP;
	}
	const std::string &program = followed->path;
	if (program.size() > run::MAX_PATH) {
		return ENAMETOOLONG;
	}
	std::vector<std::string_view> arguments;
	for (std::size_t i = 1; argv != nullptr && argv[0] != nullptr && argv[i] != nullptr; ++i) {
		arguments.emplace_back(argv[i]);
	}
	console::flush();	// what was printed here comes before what it prints
	qos::runtime::stream::out().flush();
	Places places;
	int error = 0;
	for (int fd = 0; fd < descriptors::STANDARD_COUNT && error == 0; ++fd) {
		error = place_stream(fd, table.of(fd), places);
	}
	std::uint32_t number = 0;
	if (error == 0) {
		error = start(program, arguments, environment, table.directory, places, number);
	}
	for (const auto file : places.pipes) {
		pipes::shared(file, error == 0);
	}
	if (error != 0) {
		return error;
	}
	children::add(number);
	if (pid != nullptr) {
		*pid = static_cast<pid_t>(number);
	}
	return 0;
}

int add(posix_spawn_file_actions_t *actions, Action action)
{
	if (actions == nullptr || *actions == nullptr) {
		return EINVAL;
	}
	(*actions)->list.push_back(std::move(action));
	return 0;
}

} // namespace qos::posix::spawn::detail

int posix_spawn(pid_t *__restrict pid, const char *__restrict path, const posix_spawn_file_actions_t *actions,
	const posix_spawnattr_t *__restrict attributes, char *const argv[], char *const environment[])
{
	if (path == nullptr) {
		return EFAULT;
	}
	const int before = errno;	// the result is the error
	const int error = qos::posix::spawn::detail::spawn(pid, path, actions, attributes, argv, environment);
	errno = before;
	return error;
}

// file without a '/': in the directories of this program's $PATH
int posix_spawnp(pid_t *__restrict pid, const char *__restrict file, const posix_spawn_file_actions_t *actions,
	const posix_spawnattr_t *__restrict attributes, char *const argv[], char *const environment[])
{
	if (file == nullptr) {
		return EFAULT;
	}
	const std::string_view name{file};
	if (name.empty() || name.contains('/')) {
		return posix_spawn(pid, file, actions, attributes, argv, environment);
	}
	const int before = errno;
	const char *variable = getenv("PATH");
	std::string_view directories{variable != nullptr ? variable : "/bin"};
	int error = ENOENT;
	for (bool is_last = false; !is_last;) {
		const auto colon = directories.find(':');
		is_last = colon == std::string_view::npos;
		const auto directory = directories.substr(0, colon);
		const auto candidate = std::string{directory.empty() ? "." : directory} + '/' + file;
		directories.remove_prefix(is_last ? directories.size() : colon + 1);
		struct stat status;
		if (stat(candidate.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) {
			continue;
		}
		if ((status.st_mode & S_IXUSR) == 0) {
			error = EACCES;	// unless a later directory has one
			continue;
		}
		errno = before;
		return posix_spawn(pid, candidate.c_str(), actions, attributes, argv, environment);
	}
	errno = before;
	return error;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions)
{
	*actions = new (std::nothrow) __posix_spawn_file_actions{};
	return *actions != nullptr ? 0 : ENOMEM;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *actions)
{
	delete *actions;
	*actions = nullptr;
	return 0;
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *__restrict actions, const int fd, const char *__restrict path,
	const int flags, const mode_t mode)
{
	namespace detail = qos::posix::spawn::detail;
	return detail::Table::is_valid(fd) ? detail::add(actions, {detail::Kind::OPEN, fd, -1, path, flags, mode}) : EBADF;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *actions, const int fd, const int target)
{
	namespace detail = qos::posix::spawn::detail;
	return detail::Table::is_valid(fd) && detail::Table::is_valid(target)
		? detail::add(actions, {detail::Kind::DUPLICATE, fd, target, {}, 0, 0}) : EBADF;
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *actions, const int fd)
{
	namespace detail = qos::posix::spawn::detail;
	return detail::Table::is_valid(fd) ? detail::add(actions, {detail::Kind::CLOSE, fd, -1, {}, 0, 0}) : EBADF;
}

int posix_spawn_file_actions_addchdir(posix_spawn_file_actions_t *__restrict actions, const char *__restrict path)
{
	namespace detail = qos::posix::spawn::detail;
	return detail::add(actions, {detail::Kind::CHANGE_DIRECTORY, -1, -1, path, 0, 0});
}

int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t *__restrict actions, const char *__restrict path)
{
	return posix_spawn_file_actions_addchdir(actions, path);
}

int posix_spawnattr_init(posix_spawnattr_t *attributes)
{
	*attributes = new (std::nothrow) __posix_spawnattr{};
	return *attributes != nullptr ? 0 : ENOMEM;
}

int posix_spawnattr_destroy(posix_spawnattr_t *attributes)
{
	delete *attributes;
	*attributes = nullptr;
	return 0;
}

int posix_spawnattr_getflags(const posix_spawnattr_t *__restrict attributes, short *__restrict flags)
{
	*flags = (*attributes)->flags;
	return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t *attributes, const short flags)
{
	constexpr int KNOWN = POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER
		| POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
	if ((flags & ~KNOWN) != 0) {
		return EINVAL;
	}
	(*attributes)->flags = flags;
	return 0;
}

int posix_spawnattr_getpgroup(const posix_spawnattr_t *__restrict attributes, pid_t *__restrict group)
{
	*group = (*attributes)->group;
	return 0;
}

int posix_spawnattr_setpgroup(posix_spawnattr_t *attributes, const pid_t group)
{
	(*attributes)->group = group;
	return 0;
}

int posix_spawnattr_getschedparam(const posix_spawnattr_t *__restrict attributes, struct sched_param *__restrict scheduling)
{
	*scheduling = (*attributes)->scheduling;
	return 0;
}

int posix_spawnattr_setschedparam(posix_spawnattr_t *__restrict attributes, const struct sched_param *__restrict scheduling)
{
	(*attributes)->scheduling = *scheduling;
	return 0;
}

int posix_spawnattr_getschedpolicy(const posix_spawnattr_t *__restrict attributes, int *__restrict policy)
{
	*policy = (*attributes)->policy;
	return 0;
}

int posix_spawnattr_setschedpolicy(posix_spawnattr_t *attributes, const int policy)
{
	(*attributes)->policy = policy;
	return 0;
}

int posix_spawnattr_getsigdefault(const posix_spawnattr_t *__restrict attributes, sigset_t *__restrict signals)
{
	*signals = (*attributes)->defaults;
	return 0;
}

int posix_spawnattr_setsigdefault(posix_spawnattr_t *__restrict attributes, const sigset_t *__restrict signals)
{
	(*attributes)->defaults = *signals;
	return 0;
}

int posix_spawnattr_getsigmask(const posix_spawnattr_t *__restrict attributes, sigset_t *__restrict signals)
{
	*signals = (*attributes)->mask;
	return 0;
}

int posix_spawnattr_setsigmask(posix_spawnattr_t *__restrict attributes, const sigset_t *__restrict signals)
{
	(*attributes)->mask = *signals;
	return 0;
}
