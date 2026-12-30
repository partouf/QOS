#pragma once

// dpkg's database in Ubuntu's root (data/linux/var/lib/dpkg), pkg's only
// record of Ubuntu's packages: in dpkg's own format, so that a dpkg run
// there later finds what is installed.
//
//   status              a stanza per package: its control file with "Status:
//                       install ok installed", or "unpacked" when it has a
//                       postinst (never run), and its Conffiles
//   info/NAME.list      what it installed, directories too, from the root
//   info/NAME.md5sums   its files' MD5, but for the conffiles
//   info/NAME.postinst  and its other control files, as they came
//   ../apt/extended_states  which packages came for another's sake (apt's)
//
// A package of Multi-Arch "same" has NAME:amd64 there. Paths here are
// from Ubuntu's root, without a leading '/'.

#include "ubuntu_resolver.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::ubuntu {

using Sums = std::map<std::string, std::string, std::less<>>;	// MD5 by path

struct UnpackedDeb {
	std::string control;
	std::map<std::string, std::string> scripts;	// the other control files, by name
	std::vector<std::string> paths;	// in the archive's order
	Sums sums;
	std::vector<std::string> conffiles;
};

class DpkgDatabase {
public:
	static DpkgDatabase read();

	const InstalledDebs &installed() const { return installed_; }
	std::vector<std::string> paths_of(std::string_view name) const;
	Sums sums_of(std::string_view name) const;	// the conffiles' too
	std::vector<std::string> conffiles_of(std::string_view name) const;

	// Whether they could be written
	bool save(const UnpackedDeb &package, bool is_automatic);
	bool set_automatic(std::string_view name, bool is_automatic);
	// path taken off what name installed: another package has it now
	bool disown(std::string_view name, std::string_view path) const;
	bool forget(std::string_view name);

private:
	std::string info_file(std::string_view stanza, std::string_view kind) const;
	bool write_status() const;
	bool write_automatic() const;
	void remove_info(std::string_view stanza) const;

	InstalledDebs installed_;
};

} // namespace pkg::ubuntu
