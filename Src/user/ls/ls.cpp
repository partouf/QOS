// ls [-1AaFdhlpRrStU] [NAME...]: list files and directories, as POSIX ls,
// taken from the working directory (the environment group's). Without a
// name the working directory. Files named are listed first, then each
// directory named, under "NAME:" when there is more than one name (or
// -R), a blank line between them; a link named that leads to a directory
// is listed as that directory, except with -l or -d. One name a line, sorted by name
// (listing.h, output.h for what each option does). -l shows when each was
// last written and -t sorts by it, where times are kept (FAT, /tmp; not
// the QOS volume), and for files on ext4 their mode, uid and gid instead of
// QOS's rwx and clearance. "ls -lR /" lists the whole disk. A name that doesn't
// exist: "ls: no such file or directory: NAME"
// on the standard error. Exits with 0, 1 if a name doesn't exist, 2 for an
// unknown option.
#include "listing.h"
#include "options.h"
#include "output.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <string>
#include <vector>

namespace ls::detail {

// The directory under heading (if has_heading), then with -R each
// directory in it under its own heading
void list_directory(const listing::Item &directory, const std::string &heading, const bool has_heading,
	const options::Options &options, bool &is_first, int &status)
{
	if (!is_first) {
		qos::runtime::println("");
	}
	is_first = false;
	if (has_heading) {
		qos::runtime::println("{}:", heading);
	}
	if (!listing::may_list(directory)) {
		qos::runtime::stream::out().flush();
		qos::runtime::println(qos::runtime::stream::err(), "ls: not allowed to list {}", heading);
		status = 1;
		return;
	}
	auto items = listing::read(directory, options);
	listing::add_details(items, options);
	listing::sort(items, options);
	output::print(items, options);
	if (!options.is_recursive) {
		return;
	}
	for (const auto &item : items) {
		if (listing::is_directory(item) && item.name != "." && item.name != "..") {
			const auto below = heading.ends_with('/') ? heading + item.name : heading + "/" + item.name;
			list_directory(item, below, true, options, is_first, status);
		}
	}
}

} // namespace ls::detail

int main()
{
	std::vector<std::string_view> names;
	const auto options = ls::options::parse(qos::runtime::arguments(), names);
	if (!options) {
		return 2;
	}
	const bool has_names = !names.empty();
	if (!has_names) {
		names.push_back(".");
	}
	int status = 0;
	std::vector<ls::listing::Item> files;
	std::vector<ls::listing::Item> directories;
	for (const auto name : names) {
		auto item = ls::listing::find(name);
		if (!item) {
			qos::runtime::println(qos::runtime::stream::err(), "ls: {}: {}", ls::listing::is_out_of_reach(name)
				? "not allowed" : "no such file or directory", name);
			status = 1;
		} else if ((ls::listing::is_directory(*item) || (!options->is_long && ls::listing::leads_to_directory(*item)))
			&& !options->lists_directories) {	// as GNU ls: a link named leads to its directory, but not with -l
			directories.push_back(std::move(*item));
		} else {
			files.push_back(std::move(*item));
		}
	}
	ls::listing::add_details(files, *options);
	ls::listing::add_details(directories, *options);
	ls::listing::sort(files, *options);
	ls::listing::sort(directories, *options);
	ls::output::print(files, *options);
	bool is_first = files.empty();
	const bool has_headings = options->is_recursive || files.size() + directories.size() > 1;
	for (const auto &directory : directories) {
		ls::detail::list_directory(directory, directory.name, has_headings, *options, is_first, status);
	}
	return status;
}
