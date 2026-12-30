// What ls lists: entries of the module fs, found through the working
// directory
#pragma once

#include "options.h"

#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ls::listing {

struct Item {
	std::string name;	// as shown: as given, or the entry's name in its directory
	std::string path;	// as fs takes it ("etc/motd.txt", the root "")
	fs::Entry entry;	// type, size, flags, clearance
	// When it was last written (fs::modified: seconds since 1970, UTC); 0
	// where none is kept (the QOS volume, devices) or not asked for
	std::uint32_t modified = 0;
	std::optional<fs::Ownership> ownership;	// for -l; none where the volume keeps none (only ext4 does)
};

bool is_directory(const Item &item);

// Whether item is a link that leads to a directory (followed as stat does)
bool leads_to_directory(const Item &item);

// What name names, taken from the working directory (realpath: "." and
// ".." worked out; a link is the link, not what it leads to); nullopt if
// nothing
std::optional<Item> find(std::string_view name);

// Whether name isn't there to see because a directory on the way isn't the
// program's to go through, and whether it may list directory
bool is_out_of_reach(std::string_view name);
bool may_list(const Item &directory);

// The entries of the directory item, as options say which (names starting
// with '.' only with -a or -A; . and .. with -a), in their order (sorted:
// sort()).
std::vector<Item> read(const Item &directory, const options::Options &options);

// Each item's time (-l, -t) and ownership (-l) filled in, if options need them
void add_details(std::span<Item> items, const options::Options &options);

// items in the order options say (-S, -t, -U, -r)
void sort(std::vector<Item> &items, const options::Options &options);

} // namespace ls::listing
