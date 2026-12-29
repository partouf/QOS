// A package's manifest (see manifest.h)
#include "manifest.h"
#include "package_versions.h"

#include <sajson.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace pkg::detail {

std::optional<sajson::value> member(const sajson::value &object, const std::string_view name)
{
	if (object.get_type() != sajson::TYPE_OBJECT) {
		return std::nullopt;
	}
	const sajson::string key(name.data(), name.size());
	if (object.find_object_key(key) == object.get_length()) {
		return std::nullopt;
	}
	return object.get_value_of_key(key);
}

std::optional<std::string> text_of(const sajson::value &object, const std::string_view name)
{
	const auto value = member(object, name);
	if (!value || value->get_type() != sajson::TYPE_STRING) {
		return std::nullopt;
	}
	return std::string{value->as_cstring(), value->get_string_length()};
}

std::optional<std::uint64_t> count_of(const sajson::value &object, const std::string_view name)
{
	const auto value = member(object, name);
	if (!value || (value->get_type() != sajson::TYPE_INTEGER && value->get_type() != sajson::TYPE_DOUBLE)) {
		return std::nullopt;
	}
	const double number = value->get_number_value();
	if (!(number >= 0) || number > 9007199254740992.0 || std::floor(number) != number) {
		return std::nullopt;
	}
	return static_cast<std::uint64_t>(number);
}

std::optional<std::vector<std::string>> texts_of(const sajson::value &object, const std::string_view name)
{
	std::vector<std::string> texts;
	const auto value = member(object, name);
	if (!value) {
		return texts;	// a list left out is an empty one
	}
	if (value->get_type() != sajson::TYPE_ARRAY) {
		return std::nullopt;
	}
	for (std::size_t i = 0; i < value->get_length(); ++i) {
		const auto element = value->get_array_element(i);
		if (element.get_type() != sajson::TYPE_STRING) {
			return std::nullopt;
		}
		texts.emplace_back(element.as_cstring(), element.get_string_length());
	}
	return texts;
}

using Failure = std::unexpected<std::string>;

struct NeedKey {
	std::string_view key;
	NeedKind kind;
};

constexpr NeedKey NEED_KEYS[] = {
	{"library", NeedKind::LIBRARY},
	{"module", NeedKind::MODULE},
	{"export", NeedKind::EXPORT},
	{"package", NeedKind::PACKAGE},
};

bool is_versioned(const NeedKind kind)
{
	return kind == NeedKind::LIBRARY || kind == NeedKind::PACKAGE;
}

std::expected<void, std::string> check_need(const Need &need, const std::string_view what)
{
	if (need.name.empty() || need.name.find_first_of(" \t\r\n/<>=") != std::string::npos) {
		return Failure{std::string{what} + " \"" + need.name + "\": empty, or a space, '/', '<', '>' or '='"};
	}
	if (!need.version.empty() && (!is_versioned(need.kind) || !is_package_version(need.version))) {
		return Failure{std::string{what} + " " + need.name + ": a version only for a library or package, MAJOR.MINOR.PATCH"};
	}
	return {};
}

// One entry of "needs" or "provides": an object with one of the keys of
// NEED_KEYS, and version_key (at_least, version) if it has a version
std::expected<Need, std::string> need_of(const sajson::value &object, const std::string_view list, const std::string_view version_key)
{
	if (object.get_type() != sajson::TYPE_OBJECT) {
		return Failure{"\"" + std::string{list} + "\" has an entry that isn't an object"};
	}
	std::optional<Need> found;
	for (const auto &[key, kind] : NEED_KEYS) {
		if (auto name = text_of(object, key)) {
			if (found) {
				return Failure{"\"" + std::string{list} + "\" has an entry of two kinds"};
			}
			found = Need{.kind = kind, .name = std::move(*name)};
		}
	}
	if (!found) {
		return Failure{"\"" + std::string{list} + "\" has an entry of no known kind (library, module, export, package)"};
	}
	const auto version = member(object, version_key);
	if (version) {
		auto text = text_of(object, version_key);
		if (!text) {
			return Failure{"\"" + std::string{list} + "\": " + found->name + ": " + std::string{version_key} + " isn't text"};
		}
		found->version = std::move(*text);
	}
	if (const auto checked = check_need(*found, list); !checked) {
		return Failure{checked.error()};
	}
	return *found;
}

std::expected<std::vector<Need>, std::string> needs_of(const sajson::value &root, const std::string_view list,
	const std::string_view version_key)
{
	std::vector<Need> needs;
	const auto value = member(root, list);
	if (!value) {
		return needs;	// a list left out is an empty one
	}
	if (value->get_type() != sajson::TYPE_ARRAY) {
		return Failure{"\"" + std::string{list} + "\" isn't a list"};
	}
	for (std::size_t i = 0; i < value->get_length(); ++i) {
		auto need = need_of(value->get_array_element(i), list, version_key);
		if (!need) {
			return Failure{std::move(need.error())};
		}
		needs.push_back(std::move(*need));
	}
	return needs;
}

std::expected<PackageFile, std::string> file_of(const sajson::value &object)
{
	auto path = text_of(object, "path");
	const auto size = count_of(object, "size");
	auto sha256 = text_of(object, "sha256");
	if (!path || !is_safe_path(*path)) {
		return Failure{"a file without a safe relative path"};
	}
	if (!size || !sha256 || !is_sha256(*sha256)) {
		return Failure{*path + ": no size or no sha256"};
	}
	const auto executable = member(object, "executable");
	const auto system = member(object, "system");
	const bool is_system = system && system->get_type() == sajson::TYPE_TRUE;
	if (is_system && system_place_of(*path) == SystemPlace::NONE) {
		return Failure{*path + ": not a place a system file may go"};
	}
	return PackageFile{.path = std::move(*path), .size = *size, .sha256 = std::move(*sha256),
		.is_executable = executable && executable->get_type() == sajson::TYPE_TRUE, .is_system = is_system};
}

} // namespace pkg::detail

namespace pkg {

bool is_package_name(const std::string_view name)
{
	return name.size() >= 3 && name.size() <= 50 && name.front() != '-'
		&& std::ranges::all_of(name, [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

bool is_safe_path(const std::string_view path)
{
	if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos
		|| path.find('\0') != std::string_view::npos) {
		return false;
	}
	for (std::size_t at = 0; at <= path.size();) {
		const auto end = std::min(path.find('/', at), path.size());
		const auto part = path.substr(at, end - at);
		if (part.empty() || part == "." || part == "..") {
			return false;
		}
		at = end + 1;
	}
	return true;
}

SystemPlace system_place_of(const std::string_view path)
{
	if (!is_safe_path(path)) {
		return SystemPlace::NONE;
	}
	constexpr std::string_view DATA = "data/";
	if (path.starts_with(DATA)) {
		const auto rest = path.substr(DATA.size());
		const bool is_pkgs_own = rest == "pkg" || rest.starts_with("pkg/") || rest == "var/pkg" || rest.starts_with("var/pkg/");
		return is_pkgs_own ? SystemPlace::NONE : SystemPlace::DATA;
	}
	if (path == KERNEL_PATH) {
		return SystemPlace::QOS_VOLUME;
	}
	constexpr std::size_t NAME_MAX_LENGTH = 12;	// the QOS format's
	const auto slash = path.find('/');
	if (slash == std::string_view::npos) {
		return SystemPlace::NONE;
	}
	const auto directory = path.substr(0, slash);
	const auto name = path.substr(slash + 1);
	const bool is_volume_directory = directory == "bin" || directory == "sbin" || directory == "lib" || directory == "etc"
		|| directory == "mods";
	const bool is_pkgs_own = path == "etc/links.conf" || path == "etc/libpaths" || path == "etc/update.new";
	if (!is_volume_directory || is_pkgs_own || name.size() > NAME_MAX_LENGTH || name.find('/') != std::string_view::npos
		|| !std::ranges::all_of(name, [](const char c) { return c > ' ' && c < 0x7F; })) {
		return SystemPlace::NONE;
	}
	return SystemPlace::QOS_VOLUME;
}

bool is_for_next_boot(const std::string_view path)
{
	return path == KERNEL_PATH || path.starts_with("mods/");
}

bool is_category(const std::string_view category)
{
	return !category.empty() && category.size() <= 32
		&& std::ranges::all_of(category, [](const char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

bool is_sha256(const std::string_view text)
{
	return text.size() == 64 && std::ranges::all_of(text, [](const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::expected<Need, std::string> parse_need(const std::string_view text)
{
	struct Prefix {
		std::string_view text;
		NeedKind kind;
	};
	constexpr Prefix PREFIXES[] = {
		{"so:", NeedKind::LIBRARY},
		{"module:", NeedKind::MODULE},
		{"export:", NeedKind::EXPORT},
		{"package:", NeedKind::PACKAGE},
	};
	for (const auto &prefix : PREFIXES) {
		if (text.starts_with(prefix.text)) {
			auto rest = text.substr(prefix.text.size());
			Need need{.kind = prefix.kind};
			const auto relation = rest.find_first_of(">=");
			if (relation != std::string_view::npos) {
				const auto operator_size = rest.substr(relation).starts_with(">=") ? 2 : 1;
				if (rest.substr(relation, operator_size) != ">=" && rest.substr(relation, operator_size) != "=") {
					return std::unexpected("\"" + std::string{text} + "\": a version comes after >= or =");
				}
				need.version = rest.substr(relation + operator_size);
				rest = rest.substr(0, relation);
			}
			need.name = rest;
			if (const auto checked = detail::check_need(need, text); !checked) {
				return std::unexpected(checked.error());
			}
			return need;
		}
	}
	return std::unexpected("\"" + std::string{text} + "\" is none of so:, module:, export:, package:");
}

std::string to_text(const Need &need, const bool is_provided)
{
	std::string text;
	switch (need.kind) {
	case NeedKind::LIBRARY: text = "so:"; break;
	case NeedKind::MODULE: text = "module:"; break;
	case NeedKind::EXPORT: text = "export:"; break;
	case NeedKind::PACKAGE: text = "package:"; break;
	}
	text += need.name;
	if (!need.version.empty()) {
		text += (is_provided ? "=" : ">=") + need.version;
	}
	return text;
}

std::expected<Manifest, std::string> parse_manifest(std::string text)
{
	using Failure = detail::Failure;
	const auto parsed = sajson::parse(sajson::dynamic_allocation(), sajson::mutable_string_view(text.size(), text.data()));
	if (!parsed.is_valid()) {
		return Failure{"not JSON (line " + std::to_string(parsed.get_error_line()) + ": "
			+ parsed.get_error_message_as_string() + ")"};
	}
	const auto root = parsed.get_root();
	if (root.get_type() != sajson::TYPE_OBJECT) {
		return Failure{"not a JSON object"};
	}
	if (detail::count_of(root, "format") != MANIFEST_FORMAT) {
		return Failure{"not format " + std::to_string(MANIFEST_FORMAT)};
	}
	Manifest manifest;
	const auto name = detail::text_of(root, "name");
	const auto version = detail::text_of(root, "version");
	const auto release = detail::text_of(root, "release");
	const auto arch = detail::text_of(root, "arch");
	if (!name || !is_package_name(*name)) {
		return Failure{"no name, or not one of 3 to 50 of a-z, 0-9 and '-'"};
	}
	if (!version || version->empty() || !release || release->empty() || !arch || arch->empty()) {
		return Failure{"no version, release or arch"};
	}
	manifest.name = *name;
	if (!is_package_version(*version)) {
		return Failure{"version " + *version + " isn't MAJOR.MINOR.PATCH"};
	}
	manifest.version = *version;
	manifest.upstream = detail::text_of(root, "upstream").value_or("");
	manifest.revision = detail::count_of(root, "revision").value_or(0);
	manifest.release = *release;
	manifest.arch = *arch;
	manifest.summary = detail::text_of(root, "summary").value_or("");
	manifest.description = detail::text_of(root, "description").value_or("");
	manifest.category = detail::text_of(root, "category").value_or("");
	if (!manifest.category.empty() && !is_category(manifest.category)) {
		return Failure{"category " + manifest.category + " isn't 1 to 32 of a-z, 0-9 and '-'"};
	}
	auto provides = detail::needs_of(root, "provides", "version");
	auto needs = detail::needs_of(root, "needs", "at_least");
	if (!provides || !needs) {
		return Failure{!provides ? provides.error() : needs.error()};
	}
	if (std::ranges::any_of(*provides, [](const Need &need) { return need.kind != NeedKind::LIBRARY; })) {
		return Failure{"\"provides\" lists something other than a library"};
	}
	for (auto &provided : *provides) {
		if (provided.version.empty()) {
			provided.version = manifest.version;
		}
	}
	manifest.provides = std::move(*provides);
	manifest.needs = std::move(*needs);
	const auto archive = detail::member(root, "archive");
	if (!archive) {
		return Failure{"no archive"};
	}
	const auto archive_name = detail::text_of(*archive, "name");
	const auto archive_size = detail::count_of(*archive, "size");
	const auto archive_sha256 = detail::text_of(*archive, "sha256");
	if (!archive_name || archive_name->empty() || !archive_size || !archive_sha256 || !is_sha256(*archive_sha256)) {
		return Failure{"the archive without name, size or sha256"};
	}
	manifest.archive = Archive{.name = *archive_name, .size = *archive_size, .sha256 = *archive_sha256};
	const auto files = detail::member(root, "files");
	if (!files || files->get_type() != sajson::TYPE_ARRAY) {
		return Failure{"no list of files"};
	}
	for (std::size_t i = 0; i < files->get_length(); ++i) {
		auto file = detail::file_of(files->get_array_element(i));
		if (!file) {
			return Failure{std::move(file.error())};
		}
		manifest.files.push_back(std::move(*file));
	}
	// (no std::set: sbin/update reads manifests too, without libstdc++'s library)
	std::vector<std::string_view> paths;
	for (const auto &file : manifest.files) {
		paths.push_back(file.path);
	}
	std::ranges::sort(paths);
	if (const auto twice = std::ranges::adjacent_find(paths); twice != paths.end()) {
		return Failure{std::string{*twice} + ": listed twice"};
	}
	const auto commands = detail::texts_of(root, "commands");
	if (!commands) {
		return Failure{"\"commands\" isn't a list of strings"};
	}
	for (const auto &command : *commands) {
		const auto file = std::ranges::find_if(manifest.files,
			[&command](const PackageFile &file) { return file.path == command && !file.is_system; });
		if (file == manifest.files.end() || !file->is_executable) {
			return Failure{"command " + command + " isn't an executable file of the package"};
		}
	}
	manifest.commands = *commands;
	return manifest;
}

} // namespace pkg
