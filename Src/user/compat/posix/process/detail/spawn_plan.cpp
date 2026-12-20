// What the new program's descriptors would lead to (see spawn_plan.h)
#include "process/detail/spawn_plan.h"

#include "process/children.h"
#include "console.h"
#include "descriptors.h"
#include "files/files.h"
#include "files/paths.h"
#include "files/pipes.h"
#include "threads/waiting.h"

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

namespace qos::posix::spawn::detail {

using descriptors::OpenFile;

Table::Table() : leads_to(static_cast<std::size_t>(descriptors::limit())), is_made(leads_to.size(), false)
{
	for (std::size_t fd = 0; fd < leads_to.size(); ++fd) {
		leads_to[fd] = descriptors::open_file_of(static_cast<int>(fd));
	}
}

Table::~Table()
{
	for (const int fd : opened) {
		close(fd);
	}
}

bool Table::is_valid(const int fd)
{
	return fd >= 0 && fd < descriptors::limit();
}

void Table::set(const int fd, const OpenFile file)
{
	leads_to[static_cast<std::size_t>(fd)] = file;
	is_made[static_cast<std::size_t>(fd)] = file != OpenFile::NONE;
}

OpenFile Table::of(const int fd) const
{
	return is_valid(fd) ? leads_to[static_cast<std::size_t>(fd)] : OpenFile::NONE;
}

std::string Table::in_directory(const std::string_view path) const
{
	return directory.empty() || path.starts_with('/') ? std::string{path} : directory + '/' + std::string{path};
}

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


} // namespace qos::posix::spawn::detail
