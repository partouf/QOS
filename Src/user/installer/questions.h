#pragma once
// What the installer asks, line by line, on the terminal it is on; nothing is
// written. Everything here ends with nothing at the end of the input (Ctrl+D).
#include "layout.h"

#include "qos/modules/ata.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace installer::questions {

// A partition of another disk, kept as it is
struct Kept {
	ata::Disk disk;
	std::string id;		// for etc/mounts.conf
	std::string name;	// mounted at /name
};

struct Answers {
	std::uint32_t disk;
	ata::Table table;	// what is there now
	std::vector<layout::Volume> volumes;
	std::vector<Kept> kept;
	std::string user;
	std::string password_hash;
};

std::optional<Answers> ask();

// A line, without the spaces around it; proposal if it is empty
std::optional<std::string> line(std::string_view prompt, std::string_view proposal = {});

} // namespace installer::questions
