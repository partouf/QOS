// etc/passwd, etc/group, etc/clearances and etc/homes.conf: read, and replaced
// after a change
#pragma once

#include "accounts.h"

#include "qos/modules/userenv.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace userenv::account_files {

// The clearance each file requires to be changed
struct Required {
	std::uint32_t users;
	std::uint32_t groups;
	std::uint32_t clearances;
};

struct Stored {
	accounts::Texts texts;
	Required required;
};

// A file that isn't there is empty; nothing if one can't be read
std::optional<Stored> load();

// In which order the files are written, so that what is left when it is cut
// short grants nothing
enum class Order {
	ADDING,		// the user last
	REMOVING,	// the user first
};

// Loads, has make_it change it, and writes the files that differ, if the caller may
AccountChange change(Order order, const std::function<AccountChange(accounts::Accounts &)> &make_it);

AccountChange set_clearance(std::uint32_t gid, std::uint32_t clearance);

// etc/homes.conf's place, DEFAULT without the file (homes.h)
std::string homes();
AccountChange set_homes(std::string_view place);

} // namespace userenv::account_files
