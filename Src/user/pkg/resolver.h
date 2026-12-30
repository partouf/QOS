#pragma once

// Which packages to install, upgrade or may be removed, from the cache
// alone (no network), by libsolv (the port libsolv: the SAT solver of
// zypper, dnf and mamba): each installed package, the running system as
// one more installed (and locked) package that provides the modules,
// exports and libraries it has, and every version that isn't withdrawn;
// libsolv picks the newest versions whose needs are met, orders the
// installation (dependencies first) and finds what nothing needs any more
// (solver_get_unneeded, from the packages installed by name). Needs and
// provides are libsolv's dependencies by name: "so:libz.so", "module:fs",
// "export:_ZN...", a package's own name. Versions compare as libsolv's
// (rpm's) EVRs (package_versions.h).

#include "manifest.h"
#include "records.h"

#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

// What the running system has, without packages
class SystemView {
public:
	virtual ~SystemView() = default;
	virtual bool has_library(std::string_view name) const = 0;	// lib/NAME or a non-package directory of etc/libpaths
	virtual bool has_module(std::string_view name) const = 0;
	virtual bool has_export(std::string_view name) const = 0;	// an export programs may call
};

struct Candidate {
	Manifest manifest;
	bool is_withdrawn = false;
};

// Every package the cache knows, by name: its versions for this release
// and arch (verified manifests)
using Catalogue = std::map<std::string, std::vector<Candidate>, std::less<>>;
using InstalledSet = std::map<std::string, InstalledPackage, std::less<>>;

struct Step {
	Manifest manifest;
	Reason reason;
	std::optional<std::string> replaces;	// the installed version an upgrade replaces
};

struct Plan {
	std::vector<Step> steps;	// dependencies before what needs them
};

// Installing names (and what they need); already installed ones stay
std::expected<Plan, std::string> plan_install(std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed, const SystemView &system);

// The installed versions of names again, whatever is left of their files;
// nothing else is installed or upgraded
std::expected<Plan, std::string> plan_reinstall(std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed);

// Upgrading names (every installed package when empty) to their newest
// versions whose needs are met, and what those need besides
std::expected<Plan, std::string> plan_upgrade(std::span<const std::string> names, const Catalogue &catalogue,
	const InstalledSet &installed, const SystemView &system);

// The installed packages that need something only name provides (a
// library no other installed package or the system has, or name itself)
std::vector<std::string> dependents_of(std::string_view name, const InstalledSet &installed, const SystemView &system);

// The packages installed as dependencies that nothing installed needs any
// more (after a remove), repeated until none is left
std::vector<std::string> unneeded(const InstalledSet &installed, const SystemView &system);

} // namespace pkg
