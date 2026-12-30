// The users and groups in the text of etc/passwd, etc/group and
// etc/clearances (qos/modules/userenv.h), looked up and changed: the texts
// only, the files are account_files.h's. Lines that aren't an entry, and the
// ones a change doesn't touch, stay as they are.
#pragma once

#include "qos/modules/userenv.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace userenv::accounts {

struct UserEntry {
	std::string name;
	std::string password;	// its hash; "x": none
	std::uint32_t uid;
	std::uint32_t gid;	// its default group
	std::string full_name;
	std::string home;
	std::string shell;
};

struct GroupEntry {
	std::string name;
	std::string password;
	std::uint32_t gid;
	std::vector<std::string> members;	// users' names; not those whose default group it is
};

struct ClearanceEntry {
	std::uint32_t gid;
	std::uint32_t clearance;
	std::string comment;	// what follows on the line, "# ..."
};

template <typename Entry>
struct Line {
	std::string text;
	std::optional<Entry> entry;
};

struct Texts {
	std::string users;
	std::string groups;
	std::string clearances;
};

class Accounts {
public:
	explicit Accounts(const Texts &texts);

	Texts texts() const;

	const UserEntry *user_at(std::uint32_t index) const;
	const UserEntry *user(std::uint32_t uid) const;
	const UserEntry *user(std::string_view name) const;
	const GroupEntry *group_at(std::uint32_t index) const;
	const GroupEntry *group(std::uint32_t gid) const;
	const GroupEntry *group(std::string_view name) const;
	std::optional<std::uint32_t> clearance(std::uint32_t gid) const;
	// userenv::login_clearance, without what the files require
	std::optional<std::uint32_t> clearance_at_login(const UserEntry &user) const;
	// The default group first
	std::vector<std::uint32_t> groups_of(const UserEntry &user) const;

	// As the exports of the same names
	// homes: the directory its home is in
	AccountChange add_user(std::string_view name, std::uint32_t uid, std::uint32_t gid, std::string_view homes);
	AccountChange remove_user(std::uint32_t uid);
	AccountChange set_user_text(std::uint32_t uid, UserText which, std::string_view text);
	AccountChange set_user_group(std::uint32_t uid, std::uint32_t gid);
	AccountChange add_group(std::string_view name, std::uint32_t gid);
	AccountChange remove_group(std::uint32_t gid);
	AccountChange rename_group(std::uint32_t gid, std::string_view name);
	AccountChange add_member(std::uint32_t gid, std::uint32_t uid);
	AccountChange remove_member(std::uint32_t gid, std::uint32_t uid);
	AccountChange set_clearance(std::uint32_t gid, std::uint32_t clearance);

private:
	std::vector<Line<UserEntry>> users_;
	std::vector<Line<GroupEntry>> groups_;
	std::vector<Line<ClearanceEntry>> clearances_;
};

} // namespace userenv::accounts
