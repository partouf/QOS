// What the new program's descriptors would lead to, worked out from the
// file actions, and the three places RUN gets from it (spawn_plan.cpp)
#pragma once

#include "descriptors.h"

#include "qos/modules/channels.h"

#include <sys/types.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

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

// What the new program's descriptors lead to: this program's open files
struct Table {
	std::array<descriptors::OpenFile, descriptors::DESCRIPTOR_COUNT> leads_to;
	std::array<bool, descriptors::DESCRIPTOR_COUNT> is_made;	// by a file action
	std::string directory;	// CHANGE_DIRECTORY's, "" if none
	std::vector<int> opened;	// descriptors of this program's for OPEN, closed again at the end

	Table();
	~Table();
	Table(const Table &) = delete;
	Table &operator=(const Table &) = delete;

	static bool is_valid(int fd);
	void set(int fd, descriptors::OpenFile file);
	descriptors::OpenFile of(int fd) const;
	// path as the new program means it, after CHANGE_DIRECTORY
	std::string in_directory(std::string_view path) const;
};

// The errors below are errno values, 0 for none, as posix_spawn returns them

// One file action on the table
int carry_out(const Action &action, Table &table);

enum class Start {
	ANY,	// an empty file
	BEGINNING,
	END,
};

// What RUN gets: a path for each standard stream, "" for the caller's
struct Places {
	std::array<std::string, channels::COUNT> paths;
	std::vector<descriptors::OpenFile> pipes;	// the ends among them
	Start outputs = Start::ANY;
};

int carry_out(const Action &action, Table &table);
int place_file(const int fd, const descriptors::OpenFile file, Places &places);
int place_stream(const int fd, const descriptors::OpenFile file, Places &places);

} // namespace qos::posix::spawn::detail
