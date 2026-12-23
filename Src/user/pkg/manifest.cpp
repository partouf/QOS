// A package's manifest (see manifest.h)
#include "manifest.h"
#include "package_versions.h"

#include <sajson.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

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

std::expected<std::vector<Need>, std::string> needs_of(const sajson::value &root, const std::string_view name)
{
	const auto texts = texts_of(root, name);
	if (!texts) {
		return Failure{"\"" + std::string{name} + "\" isn't a list of strings"};
	}
	std::vector<Need> needs;
	for (const auto &text : *texts) {
		auto need = parse_need(text);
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
	return PackageFile{.path = std::move(*path), .size = *size, .sha256 = std::move(*sha256),
		.is_executable = executable && executable->get_type() == sajson::TYPE_TRUE};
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
		if (text.starts_with(prefix.text) && text.size() > prefix.text.size()) {
			const auto name = text.substr(prefix.text.size());
			if (name.find_first_of(" \t\r\n/") != std::string_view::npos) {
				return std::unexpected("\"" + std::string{text} + "\": a name with a space or '/'");
			}
			return Need{.kind = prefix.kind, .name = std::string{name}};
		}
	}
	return std::unexpected("\"" + std::string{text} + "\" is none of so:, module:, export:, package:");
}

std::string to_text(const Need &need)
{
	switch (need.kind) {
	case NeedKind::LIBRARY: return "so:" + need.name;
	case NeedKind::MODULE: return "module:" + need.name;
	case NeedKind::EXPORT: return "export:" + need.name;
	case NeedKind::PACKAGE: return "package:" + need.name;
	}
	return need.name;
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
	auto provides = detail::needs_of(root, "provides");
	auto needs = detail::needs_of(root, "needs");
	if (!provides || !needs) {
		return Failure{!provides ? provides.error() : needs.error()};
	}
	if (std::ranges::any_of(*provides, [](const Need &need) { return need.kind != NeedKind::LIBRARY; })) {
		return Failure{"\"provides\" lists something other than so:"};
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
	std::set<std::string> paths;
	for (std::size_t i = 0; i < files->get_length(); ++i) {
		auto file = detail::file_of(files->get_array_element(i));
		if (!file) {
			return Failure{std::move(file.error())};
		}
		if (!paths.insert(file->path).second) {
			return Failure{file->path + ": listed twice"};
		}
		manifest.files.push_back(std::move(*file));
	}
	const auto commands = detail::texts_of(root, "commands");
	if (!commands) {
		return Failure{"\"commands\" isn't a list of strings"};
	}
	for (const auto &command : *commands) {
		const auto file = std::ranges::find(manifest.files, command, &PackageFile::path);
		if (file == manifest.files.end() || !file->is_executable) {
			return Failure{"command " + command + " isn't an executable file of the package"};
		}
	}
	manifest.commands = *commands;
	return manifest;
}

} // namespace pkg
