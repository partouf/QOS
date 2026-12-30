#pragma once

// Ubuntu's packages put into Ubuntu's root on QOS (data/linux), as dpkg
// does, without running their scripts: each file beside its place first,
// put into place when the whole package came and nothing in it is
// another package's; a conffile the user changed stays, the new one beside
// it as PATH.dpkg-dist. Hard links become copies (fs has none). The names
// of its programs get links in data/bin (etc/links.conf).

#include "dpkg_database.h"

#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::ubuntu::installing {

// Which package each path in Ubuntu's root is of: an Ubuntu package's
// name, or qos_owner's for one of QOS's (the C library)
using Owners = std::map<std::string, std::string, std::less<>>;
Owners owners_of(const DpkgDatabase &database);
std::string qos_owner(std::string_view package);

struct Result {
	std::vector<std::string> commands;	// linked from data/bin
	std::vector<std::string> warnings;
};

// The .deb at path installed over its older version; owners kept up to date
std::expected<Result, std::string> install(std::string_view deb_path, const DebStep &step, bool is_linked,
	DpkgDatabase &database, Owners &owners);

std::expected<Result, std::string> remove(const std::string &name, DpkgDatabase &database, Owners &owners);

// What is missing or changed
std::vector<std::string> verify(const std::string &name, const DpkgDatabase &database);

// Whether one of its programs is linked from data/bin
bool has_links(const std::string &name, const DpkgDatabase &database);

} // namespace pkg::ubuntu::installing
