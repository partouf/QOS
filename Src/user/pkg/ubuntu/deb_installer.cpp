// Ubuntu's packages installed and removed (see deb_installer.h)
#include "deb_installer.h"
#include "../files.h"
#include "../layout.h"
#include "deb_file.h"
#include "dependencies.h"
#include "md5.h"
#include "rooted_paths.h"
#include "stanzas.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>

namespace pkg::ubuntu::installing::detail {

constexpr std::string_view ROOT = "data/linux";
constexpr std::string_view NEW_SUFFIX = ".dpkg-new";	// dpkg's own names
constexpr std::string_view KEPT_SUFFIX = ".dpkg-dist";
constexpr std::size_t PIECE = 256 * 1024;
constexpr std::uint32_t USUAL_MODE = 0644;	// what fs gives a new file
constexpr std::uint32_t PERMISSIONS = 0777;	// no set-user and set-group: their files are root's here

std::string place_of(const std::string_view path)
{
	return std::string{ROOT} + "/" + std::string{path};
}

bool is_there(const std::string_view place)
{
	fs::Entry entry;
	return fs::status(place, entry);
}

// The control archive's files
class ControlFiles : public TarSink {
public:
	bool begin_file(const std::string_view path, std::uint64_t, std::uint32_t) override
	{
		current_ = &files[std::string{path}];
		return !path.contains('/');
	}
	bool file_data(const std::span<const std::byte> bytes) override
	{
		current_->append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return true;
	}
	bool end_file() override { return true; }
	bool directory(std::string_view) override { return true; }

	std::map<std::string, std::string> files;

private:
	std::string *current_ = nullptr;
};

// The data archive written beside its places
class Unpacker : public TarSink {
public:
	Unpacker(const std::string_view name, const ControlFiles &control, const InstalledDebs &installed, const Owners &owners)
		: name_{name}, control_{control}, installed_{installed}, owners_{owners}
	{
	}

	~Unpacker() override
	{
		for (const auto &path : written) {
			static_cast<void>(fs::remove(place_of(path) + std::string{NEW_SUFFIX}));
		}
	}

	bool begin_file(const std::string_view given, std::uint64_t, const std::uint32_t mode) override
	{
		const auto path = own_path(given);
		if (!path) {
			return false;
		}
		current_ = *path;
		mode_ = mode & PERMISSIONS;
		new_place_ = place_of(current_) + std::string{NEW_SUFFIX};
		if (!make_directory(files::directory_of(new_place_))) {
			return false;
		}
		if (!fs::create(new_place_) && (!fs::remove(new_place_) || !fs::create(new_place_))) {	// one an earlier run left
			return refuse(new_place_ + ": can't be made");
		}
		written.push_back(current_);
		digest_ = std::make_unique<Md5>();
		offset_ = 0;
		return true;
	}

	bool file_data(const std::span<const std::byte> bytes) override
	{
		digest_->add(bytes);
		pending_.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return pending_.size() < PIECE || write_pending();
	}

	bool end_file() override
	{
		if (!write_pending()) {
			return false;
		}
		sums.emplace(current_, digest_->finish());
		return set_mode();
	}

	bool directory(const std::string_view given) override
	{
		const auto path = paths::from_root(given);
		if (!path) {
			return given == "." || refuse(std::string{given} + ": not a path in Ubuntu's root");
		}
		if (seen_.insert(*path).second) {
			all.push_back(*path);
		}
		return make_directory(place_of(*path));
	}

	bool symbolic_link(const std::string_view given, const std::string_view target) override
	{
		const auto path = own_path(given);
		if (!path) {
			return false;
		}
		const auto here = paths::link_target(*path, target);
		if (!here) {
			return refuse("/" + *path + ": a link out of Ubuntu's root (" + std::string{target} + ")");
		}
		links.emplace_back(*path, *here);
		return make_directory(files::directory_of(place_of(*path)));
	}

	bool hard_link(const std::string_view given, const std::string_view file) override
	{
		const auto from = paths::from_root(file);
		const auto sum = from ? sums.find(*from) : sums.end();
		if (sum == sums.end()) {
			return refuse(std::string{given} + ": a hard link to " + std::string{file} + ", which isn't in the package");
		}
		const auto source = place_of(*from) + std::string{NEW_SUFFIX};
		fs::Entry entry;
		const bool is_executable = fs::status(source, entry) && (entry.flags & fs::EXECUTABLE) != 0;
		if (!begin_file(given, 0, is_executable ? 0755 : USUAL_MODE)) {
			return false;
		}
		std::vector<char> piece(PIECE);
		for (std::uint64_t at = 0; at < entry.size;) {
			const auto got = fs::read(source, at, piece);
			if (got == 0 || got == fs::FAILED || !file_data(std::as_bytes(std::span{piece}.first(got)))) {
				return refuse(source + ": can't be copied");
			}
			at += got;
		}
		return end_file();
	}

	const std::string &problem() const { return problem_; }

	std::vector<std::string> all;	// every path, in the archive's order
	std::vector<std::string> written;	// the files, still with NEW_SUFFIX
	std::vector<std::pair<std::string, std::string>> links;	// path and target
	Sums sums;

private:
	bool refuse(std::string why)
	{
		if (problem_.empty()) {
			problem_ = std::move(why);
		}
		return false;
	}

	// Where a file or link goes, if this package may put it there
	std::optional<std::string> own_path(const std::string_view given)
	{
		auto path = paths::from_root(given);
		if (!path) {
			refuse(std::string{given} + ": not a path in Ubuntu's root");
			return std::nullopt;
		}
		if (!seen_.insert(*path).second) {
			refuse("/" + *path + ": twice in the package");
			return std::nullopt;
		}
		const auto owner = owners_.find(*path);
		if (owner != owners_.end() && owner->second != name_ && !may_replace(owner->second)) {
			refuse("/" + place_of(*path) + " belongs to " + (owner->second.contains(' ') ? "" : "ubuntu:") + owner->second);
			return std::nullopt;
		}
		all.push_back(*path);
		return path;
	}

	// Whether the package takes files over from other ("Replaces")
	bool may_replace(const std::string_view other) const
	{
		const auto control = control_.files.find("control");	// it comes before the data
		const auto package = installed_.find(other);
		return control != control_.files.end() && package != installed_.end()
			&& std::ranges::any_of(relations_in(field(control->second, "Replaces")), [&](const Alternatives &replaced) {
				   return replaced.front().name == other
					   && is_met_by(replaced.front(), field(package->second.stanza, "Version"));
			   });
	}

	bool make_directory(const std::string_view place)
	{
		if (made_.contains(place)) {
			return true;
		}
		if (!files::make_directories(place)) {
			return refuse(std::string{place} + ": can't be made (needs sudo?)");
		}
		made_.emplace(place);
		return true;
	}

	bool write_pending()
	{
		std::size_t done = 0;
		while (done < pending_.size()) {
			const auto written_now = fs::write(new_place_, offset_, std::span<const char>{pending_}.subspan(done));
			if (written_now == 0 || written_now == fs::FAILED) {
				return refuse(new_place_ + ": can't be written (no room?)");
			}
			offset_ += written_now;
			done += written_now;
		}
		pending_.clear();
		return true;
	}

	bool set_mode()
	{
		if (mode_ == USUAL_MODE) {
			return true;
		}
		const fs::Ownership wanted{.mode = mode_, .user = fs::AS_IT_IS, .group = fs::AS_IT_IS};
		const auto result = fs::set_ownership(new_place_, wanted);
		const bool is_set = result == fs::OwnershipResult::DONE
			|| (result == fs::OwnershipResult::NOT_KEPT && ((mode_ & 0111) == 0 || fs::set_flags(new_place_, fs::EXECUTABLE)));
		return is_set || refuse(new_place_ + ": its mode can't be set");
	}

	const std::string name_;
	const ControlFiles &control_;
	const InstalledDebs &installed_;
	const Owners &owners_;
	std::set<std::string, std::less<>> seen_;
	std::set<std::string, std::less<>> made_;	// directories known to be there
	std::string current_;
	std::uint32_t mode_ = USUAL_MODE;
	std::string new_place_;
	std::unique_ptr<Md5> digest_;
	std::uint64_t offset_ = 0;
	std::string pending_;
	std::string problem_;
};

std::expected<void, std::string> read_deb(const std::string_view path, ControlFiles &control, Unpacker &data)
{
	const auto size = fs::size(path);
	DebFile deb{control, data};
	std::vector<char> piece(PIECE);
	for (std::uint64_t offset = 0; offset < size;) {
		const auto got = fs::read(path, offset, piece);
		if (got == 0 || got == fs::FAILED) {
			return std::unexpected(std::string{path} + ": can't be read");
		}
		if (!deb.add(std::as_bytes(std::span{piece}.first(got)))) {
			return std::unexpected(data.problem().empty() ? deb.error() : data.problem());
		}
		offset += got;
	}
	if (!deb.is_complete()) {
		return std::unexpected("the .deb file is cut short");
	}
	return {};
}

// Whether what is at a conffile's place is the user's: changed since the
// package put it there, or there without it
bool is_users(const std::string &path, const Sums &old_sums, const std::string_view new_sum)
{
	const auto place = place_of(path);
	if (!is_there(place)) {
		return false;
	}
	const auto sum = md5_of_file(place);
	const auto old = old_sums.find(path);
	return sum != new_sum && (old == old_sums.end() || old->second != sum);
}

bool is_program(const std::string_view path)
{
	for (const std::string_view directory : {"usr/bin/", "usr/sbin/", "usr/games/"}) {
		if (path.starts_with(directory) && path.size() > directory.size() && !path.substr(directory.size()).contains('/')) {
			return true;
		}
	}
	return false;
}

// Its link's place: data/bin/NAME
std::string link_place(const std::string_view program)
{
	return std::string{layout::COMMANDS} + program.substr(program.rfind('/'));
}

bool is_linked(const std::string_view program)
{
	return layout::link_target(link_place(program)) == place_of(program);
}

// The programs' links made; what is in the way stays
void link_programs(const std::vector<std::string> &all, Result &result)
{
	for (const auto &path : all) {
		if (!is_program(path)) {
			continue;
		}
		const auto place = link_place(path);
		const std::string name{path.substr(path.rfind('/') + 1)};
		if (is_linked(path)) {
			result.commands.push_back(name);
		} else if (is_there(place)) {
			result.warnings.push_back("/" + place + " is there already: no link (run /" + place_of(path) + ")");
		} else if (files::make_directories(layout::COMMANDS) && layout::add_link(place, place_of(path))) {
			result.commands.push_back(name);
		} else {
			result.warnings.push_back("/" + place + ": no link could be made (needs sudo?)");
		}
	}
}

// What was the package's and isn't any more: files, links, and
// directories nothing is left in
void remove_paths(const std::vector<std::string> &gone, const std::string_view name, Owners &owners, Result &result)
{
	for (const auto &path : gone | std::views::reverse) {	// a directory after what is in it
		const auto owner = owners.find(path);
		if (owner != owners.end() && owner->second != name) {
			continue;
		}
		const auto place = place_of(path);
		if (is_program(path) && is_linked(path)) {
			static_cast<void>(layout::remove_link(link_place(path)));
		}
		fs::Entry entry;
		if (fs::status(place, entry)) {
			if (entry.type == fs::Type::DIRECTORY) {
				if (!files::names_in(place).empty()) {
					continue;
				}
			}
			if (!fs::remove(place)) {
				result.warnings.push_back("/" + place + ": can't be removed");
			}
		}
		if (owner != owners.end()) {
			owners.erase(owner);
		}
	}
}

} // namespace pkg::ubuntu::installing::detail

namespace pkg::ubuntu::installing {

Owners owners_of(const DpkgDatabase &database)
{
	Owners owners;
	for (const auto &[name, package] : database.installed()) {
		for (const auto &path : database.paths_of(name)) {
			fs::Entry entry;
			// a directory is everyone's; only for paths several packages have it needs a look
			if (const auto [other, is_new] = owners.emplace(path, name); !is_new && fs::status(detail::place_of(path), entry)
				&& entry.type == fs::Type::DIRECTORY) {
				owners.erase(other);
			}
		}
	}
	return owners;
}

std::string qos_owner(const std::string_view package)
{
	return "the QOS package " + std::string{package};	// no Ubuntu package's name has a space
}

std::expected<Result, std::string> install(const std::string_view deb_path, const DebStep &step, const bool is_linked,
	DpkgDatabase &database, Owners &owners)
{
	detail::ControlFiles control;
	detail::Unpacker data{step.name, control, database.installed(), owners};
	if (const auto read = detail::read_deb(deb_path, control, data); !read) {
		return std::unexpected(read.error());
	}
	UnpackedDeb package{.control = std::move(control.files["control"]), .scripts = std::move(control.files), .paths = data.all,
		.sums = data.sums, .conffiles = {}};
	if (field(package.control, "Package") != step.name || field(package.control, "Version") != field(step.stanza, "Version")) {
		return std::unexpected("its control file names another package or version");
	}
	for (const auto own : {"control", "md5sums"}) {	// kept in the database's own way
		package.scripts.erase(own);
	}
	const auto conffiles = package.scripts.find("conffiles");
	for (const auto line : (conffiles == package.scripts.end() ? std::string_view{} : std::string_view{conffiles->second})
			| std::views::split('\n')) {
		const std::string_view path{line};
		if (const auto here = path.starts_with('/') ? paths::from_root(path.substr(1)) : std::nullopt; here && data.sums.contains(*here)) {
			package.conffiles.push_back(*here);
		}
	}

	Result result;
	const auto old_paths = database.paths_of(step.name);
	const auto old_sums = database.sums_of(step.name);
	for (const auto &path : data.written) {
		const auto place = detail::place_of(path);
		const bool is_kept = std::ranges::contains(package.conffiles, path)
			&& detail::is_users(path, old_sums, data.sums.at(path));
		if (is_kept) {
			result.warnings.push_back("/" + place + " was changed: kept, the package's is " + path.substr(path.rfind('/') + 1)
				+ std::string{detail::KEPT_SUFFIX});
		}
		if (!fs::rename(place + std::string{detail::NEW_SUFFIX}, is_kept ? place + std::string{detail::KEPT_SUFFIX} : place)) {
			return std::unexpected("/" + place + ": can't be put in place");
		}
	}
	data.written.clear();
	for (const auto &[path, target] : data.links) {
		const auto place = detail::place_of(path);
		if (files::is_directory(place) && !layout::link_target(place)) {
			continue;	// as dpkg: a directory there stays
		}
		static_cast<void>(fs::remove(place));
		if (fs::make_link(place, target) != fs::LinkResult::MADE) {
			return std::unexpected("/" + place + ": the link can't be made");
		}
	}
	const std::set<std::string, std::less<>> now{data.all.begin(), data.all.end()};
	std::vector<std::string> gone;
	std::ranges::copy_if(old_paths, std::back_inserter(gone), [&now](const std::string &path) { return !now.contains(path); });
	detail::remove_paths(gone, step.name, owners, result);
	for (const auto &path : data.all) {
		if (data.sums.contains(path) || std::ranges::contains(data.links, path, &std::pair<std::string, std::string>::first)) {
			auto &owner = owners[path];
			if (!owner.empty() && owner != step.name && !database.disown(owner, path)) {	// it "Replaces" that one
				return std::unexpected("dpkg's database can't be written");
			}
			owner = step.name;
		}
	}
	if (!database.save(package, step.is_automatic)) {
		return std::unexpected("installed, but dpkg's database can't be written");
	}
	if (is_linked) {
		detail::link_programs(data.all, result);
	}
	return result;
}

std::expected<Result, std::string> remove(const std::string &name, DpkgDatabase &database, Owners &owners)
{
	Result result;
	auto paths = database.paths_of(name);
	const auto sums = database.sums_of(name);
	for (const auto &path : database.conffiles_of(name)) {
		if (detail::is_users(path, sums, {})) {
			result.warnings.push_back("/" + detail::place_of(path) + " was changed: kept");
			std::erase(paths, path);
		} else {
			static_cast<void>(fs::remove(detail::place_of(path) + std::string{detail::KEPT_SUFFIX}));
		}
	}
	detail::remove_paths(paths, name, owners, result);
	if (!database.forget(name)) {
		return std::unexpected("dpkg's database can't be written");
	}
	return result;
}

std::vector<std::string> verify(const std::string &name, const DpkgDatabase &database)
{
	std::vector<std::string> problems;
	const auto sums = database.sums_of(name);
	const auto conffiles = database.conffiles_of(name);
	for (const auto &path : database.paths_of(name)) {
		const auto place = detail::place_of(path);
		const auto sum = sums.find(path);
		if (!detail::is_there(place)) {
			problems.push_back("/" + place + ": missing");
		} else if (sum != sums.end() && !std::ranges::contains(conffiles, path) && md5_of_file(place) != sum->second) {
			problems.push_back("/" + place + ": changed (MD5)");
		}
	}
	return problems;
}

bool has_links(const std::string &name, const DpkgDatabase &database)
{
	return std::ranges::any_of(database.paths_of(name),
		[](const std::string &path) { return detail::is_program(path) && detail::is_linked(path); });
}

} // namespace pkg::ubuntu::installing
