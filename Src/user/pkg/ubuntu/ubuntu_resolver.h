#pragma once

// Which of Ubuntu's packages to install, upgrade or may be removed, by
// libsolv with Debian's rules (its versions, alternatives, virtual
// packages, Conflicts and Breaks), from the package lists alone. Of the
// 70000 packages only those a question can reach go to libsolv.
// Recommends and Suggests aren't followed. Pure.

#include "package_list.h"

#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::ubuntu {

struct InstalledDeb {
	std::string stanza;	// from dpkg's status file
	bool is_automatic = false;	// for another package's sake: autoremove may take it
};
using InstalledDebs = std::map<std::string, InstalledDeb, std::less<>>;

struct DebStep {
	std::string name;
	std::string stanza;	// from the package lists
	bool is_automatic;
	std::optional<std::string> replaces;	// the installed version
};

// Installing names and what they need, dependencies first; what is installed stays
std::expected<std::vector<DebStep>, std::string> plan_install(std::span<const std::string> names, const PackageList &list,
	const InstalledDebs &installed);
// Upgrading names (all when empty) to the lists' versions, with what those need
std::expected<std::vector<DebStep>, std::string> plan_upgrade(std::span<const std::string> names, const PackageList &list,
	const InstalledDebs &installed);
// The installed packages that would have to go with names
std::vector<std::string> dependents_of(std::span<const std::string> names, const InstalledDebs &installed);
// The automatic packages nothing needs any more
std::vector<std::string> unneeded(const InstalledDebs &installed);

// QOS's packages that these packages need (from_qos.h)
std::set<std::string> needs_from_qos(std::span<const std::string_view> stanzas);

} // namespace pkg::ubuntu
