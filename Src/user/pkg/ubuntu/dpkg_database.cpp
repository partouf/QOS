// dpkg's database (see dpkg_database.h)
#include "dpkg_database.h"
#include "../files.h"
#include "../layout.h"
#include "stanzas.h"

#include "qos/modules/fs.h"

#include <algorithm>

namespace pkg::ubuntu::detail {

constexpr std::string_view STATUS = "data/linux/var/lib/dpkg/status";
constexpr std::string_view INFO = "data/linux/var/lib/dpkg/info/";
constexpr std::string_view AUTOMATIC = "data/linux/var/lib/apt/extended_states";

// use(line) for each line of text that isn't empty
template <typename Use>
void for_each_line(const std::string_view text, Use use)
{
	for (std::size_t at = 0; at < text.size();) {
		const auto end = std::min(text.find('\n', at), text.size());
		if (end != at) {
			use(text.substr(at, end - at));
		}
		at = end + 1;
	}
}

bool write_file(const std::string_view path, const std::string_view text)
{
	return files::make_directories(files::directory_of(path)) && files::write_whole(path, text);
}

// The control file as status has it
std::string status_stanza(const UnpackedDeb &package)
{
	std::string stanza = package.control;
	while (stanza.ends_with('\n')) {
		stanza.pop_back();
	}
	stanza += '\n';
	stanza.insert(stanza.find('\n') + 1,	// behind its first line, Package
		package.scripts.contains("postinst") ? "Status: install ok unpacked\n" : "Status: install ok installed\n");
	if (!package.conffiles.empty()) {
		stanza += "Conffiles:\n";
		for (const auto &path : package.conffiles) {
			const auto sum = package.sums.find(path);
			stanza += " /" + path + " " + (sum == package.sums.end() ? "newconffile" : sum->second) + "\n";
		}
	}
	return stanza;
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

DpkgDatabase DpkgDatabase::read()
{
	DpkgDatabase database;
	const auto status = files::read_whole(detail::STATUS).value_or(std::string{});
	for (std::size_t at = 0; at < status.size();) {
		const auto stanza = next_stanza(status, at);
		if (const auto name = field(stanza, "Package"); !name.empty()) {
			database.installed_[std::string{name}].stanza = std::string{stanza} + "\n";
		}
	}
	const auto automatic = files::read_whole(detail::AUTOMATIC).value_or(std::string{});
	for (std::size_t at = 0; at < automatic.size();) {
		const auto stanza = next_stanza(automatic, at);
		const auto package = database.installed_.find(field(stanza, "Package"));
		if (package != database.installed_.end()) {
			package->second.is_automatic = field(stanza, "Auto-Installed") == "1";
		}
	}
	return database;
}

std::string DpkgDatabase::info_file(const std::string_view stanza, const std::string_view kind) const
{
	const bool is_per_arch = field(stanza, "Multi-Arch") == "same";
	return std::string{detail::INFO} + std::string{field(stanza, "Package")} + (is_per_arch ? ":amd64." : ".") + std::string{kind};
}

std::vector<std::string> DpkgDatabase::paths_of(const std::string_view name) const
{
	std::vector<std::string> paths;
	const auto package = installed_.find(name);
	if (package != installed_.end()) {
		const auto text = files::read_whole(info_file(package->second.stanza, "list")).value_or(std::string{});
		detail::for_each_line(text, [&paths](const std::string_view line) {
			if (line != "/.") {
				paths.emplace_back(line.substr(1));
			}
		});
	}
	return paths;
}

bool DpkgDatabase::disown(const std::string_view name, const std::string_view path) const
{
	const auto package = installed_.find(name);
	if (package == installed_.end()) {
		return true;
	}
	const auto without = [&](const std::string_view kind, const std::string_view line_end) {
		std::string kept;
		detail::for_each_line(files::read_whole(info_file(package->second.stanza, kind)).value_or(std::string{}),
			[&](const std::string_view line) {
				if (!line.ends_with(line_end)) {
					kept += std::string{line} + "\n";
				}
			});
		return detail::write_file(info_file(package->second.stanza, kind), kept);
	};
	// only the whole path fits between a line's start and its end
	return without("list", "/" + std::string{path}) && without("md5sums", "  " + std::string{path});
}

std::vector<std::string> DpkgDatabase::conffiles_of(const std::string_view name) const
{
	std::vector<std::string> paths;
	const auto package = installed_.find(name);
	if (package != installed_.end()) {
		detail::for_each_line(field(package->second.stanza, "Conffiles"), [&paths](const std::string_view line) {
			paths.emplace_back(line.substr(2, line.rfind(' ') - 2));	// " /PATH MD5"
		});
	}
	return paths;
}

Sums DpkgDatabase::sums_of(const std::string_view name) const
{
	Sums sums;
	const auto package = installed_.find(name);
	if (package == installed_.end()) {
		return sums;
	}
	constexpr std::size_t SUM = 32;
	const auto text = files::read_whole(info_file(package->second.stanza, "md5sums")).value_or(std::string{});
	detail::for_each_line(text, [&sums](const std::string_view line) {	// "MD5  PATH"
		if (line.size() > SUM + 2) {
			sums.emplace(line.substr(SUM + 2), line.substr(0, SUM));
		}
	});
	detail::for_each_line(field(package->second.stanza, "Conffiles"), [&sums](const std::string_view line) {
		const auto space = line.rfind(' ');
		sums.emplace(line.substr(2, space - 2), line.substr(space + 1));
	});
	return sums;
}

bool DpkgDatabase::save(const UnpackedDeb &package, const bool is_automatic)
{
	const std::string name{field(package.control, "Package")};
	const auto old = installed_.find(name);
	if (old != installed_.end()) {
		remove_info(old->second.stanza);
	}
	std::string list = "/.\n";
	for (const auto &path : package.paths) {
		list += "/" + path + "\n";
	}
	std::string sums;
	for (const auto &[path, sum] : package.sums) {
		if (!std::ranges::contains(package.conffiles, path)) {
			sums += sum + "  " + path + "\n";
		}
	}
	bool is_written = detail::write_file(std::string{detail::INFO} + "format", "1\n")
		&& detail::write_file(info_file(package.control, "list"), list)
		&& detail::write_file(info_file(package.control, "md5sums"), sums);
	for (const auto &[kind, text] : package.scripts) {
		const auto path = info_file(package.control, kind);
		is_written = is_written && detail::write_file(path, text);
		if (text.starts_with("#!")) {
			static_cast<void>(fs::set_flags(path, fs::EXECUTABLE));
		}
	}
	installed_[name] = {.stanza = detail::status_stanza(package), .is_automatic = is_automatic};
	return is_written && write_automatic() && write_status();
}

bool DpkgDatabase::set_automatic(const std::string_view name, const bool is_automatic)
{
	const auto package = installed_.find(name);
	if (package == installed_.end() || package->second.is_automatic == is_automatic) {
		return true;
	}
	package->second.is_automatic = is_automatic;
	return write_automatic();
}

bool DpkgDatabase::forget(const std::string_view name)
{
	const auto package = installed_.find(name);
	if (package == installed_.end()) {
		return true;
	}
	const auto stanza = std::move(package->second.stanza);
	installed_.erase(package);
	if (!write_status() || !write_automatic()) {
		return false;
	}
	remove_info(stanza);
	return true;
}

bool DpkgDatabase::write_status() const
{
	std::string text;
	for (const auto &[name, package] : installed_) {
		text += package.stanza + "\n";
	}
	return detail::write_file(detail::STATUS, text);
}

bool DpkgDatabase::write_automatic() const
{
	std::string text;
	for (const auto &[name, package] : installed_) {
		if (package.is_automatic) {
			text += "Package: " + name + "\nArchitecture: amd64\nAuto-Installed: 1\n\n";
		}
	}
	return detail::write_file(detail::AUTOMATIC, text);
}

void DpkgDatabase::remove_info(const std::string_view stanza) const
{
	const auto start = info_file(stanza, "").substr(detail::INFO.size());
	for (const auto &file : files::names_in(detail::INFO.substr(0, detail::INFO.size() - 1))) {
		if (file.starts_with(start) && !std::string_view{file}.substr(start.size()).contains('.')) {
			static_cast<void>(fs::remove(std::string{detail::INFO} + file));
		}
	}
}

} // namespace pkg::ubuntu
