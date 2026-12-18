// What ls lists: entries of the module fs, found through the working
// directory
#pragma once

#include "options.h"

#include "qos/modules/fs.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ls::listing {

struct Item {
	std::string name;	// as shown: as given, or the entry's name in its directory
	std::string path;	// as fs takes it ("etc/motd.txt", the root "")
	fs::Entry entry;	// type, size, flags, group
};

bool is_directory(const Item &item);

// Whether item is a link that leads to a directory (followed as stat does)
bool leads_to_directory(const Item &item);

// What name names, taken from the working directory (realpath: "." and
// ".." worked out; a link is the link, not what it leads to); nullopt if
// nothing
std::optional<Item> find(std::string_view name);

// The entries of the directory item, as options say which (names starting
// with '.' only with -a or -A; . and .. with -a), in their order (sorted:
// sort()). A name longer than fs::Entry holds is shown cut short (the
// module fs gives no more of it).
std::vector<Item> read(const Item &directory, const options::Options &options);

// items in the order options say (-S, -U, -r)
void sort(std::vector<Item> &items, const options::Options &options);

} // namespace ls::listing
