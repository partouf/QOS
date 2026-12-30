#pragma once

// Ubuntu's package lists (dists/SUITE/COMPONENT/binary-amd64/Packages) as
// pkg keeps them: the same format, only the fields it uses (about a third
// of the size). Pure.

#include "dependencies.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::ubuntu {

// A list as it comes, a piece at a time, cut down to the fields kept
class ListFilter {
public:
	void add(std::string_view piece);
	// What was kept since the last call (the rest of the last line with finish)
	std::string take();
	void finish();

private:
	void add_line(std::string_view line);

	std::string line_;	// begun, its end still to come
	std::string kept_;
	bool is_kept_ = false;	// the field the last line belongs to
};

// The packages of all lists, by name; of one in several lists the newest version
class PackageList {
public:
	explicit PackageList(std::vector<std::string> lists);
	PackageList(const PackageList &) = delete;	// the views below go into lists_
	PackageList &operator=(const PackageList &) = delete;

	struct Package {
		std::string_view name;
		std::string_view stanza;
	};

	// The package's stanza; empty if there is none
	std::string_view find(std::string_view name) const;
	// The packages whose Provides names it
	std::vector<Package> providers_of(std::string_view name) const;
	const std::vector<Package> &packages() const { return packages_; }

	// Those with text in name or description (upper and lower case the
	// same): that name first, then those with it in the name, then the rest
	std::vector<Package> search(std::string_view text) const;

private:
	std::vector<std::string> lists_;
	std::vector<Package> packages_;	// by name
	std::vector<Package> provided_;	// by the provided name
};

} // namespace pkg::ubuntu
