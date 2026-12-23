// The cache's records as text (see records.h)
#include "records.h"

#include <algorithm>
#include <charconv>
#include <optional>

namespace pkg::detail {

// A record's lines, each split into its first `words` words and the rest
class Lines {
public:
	explicit Lines(const std::string_view text)
		: text_{text}
	{
	}

	// The next line that isn't empty; false at the end
	bool next(std::string_view &line)
	{
		while (at_ < text_.size()) {
			const auto end = std::min(text_.find('\n', at_), text_.size());
			line = text_.substr(at_, end - at_);
			at_ = end + 1;
			++number_;
			if (line.ends_with('\r')) {
				line.remove_suffix(1);
			}
			if (!line.empty()) {
				return true;
			}
		}
		return false;
	}

	std::string where() const { return "line " + std::to_string(number_); }

private:
	std::string_view text_;
	std::size_t at_ = 0;
	std::size_t number_ = 0;
};

// The first word of line (taken off it)
std::string_view word_of(std::string_view &line)
{
	const auto space = std::min(line.find(' '), line.size());
	const auto word = line.substr(0, space);
	line = space < line.size() ? line.substr(space + 1) : std::string_view{};
	return word;
}

template <typename Number>
std::optional<Number> number_of(const std::string_view text)
{
	Number value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

using Failure = std::unexpected<std::string>;

} // namespace pkg::detail

namespace pkg {

std::string format_state(const PackageState &state)
{
	std::string text = "application " + state.application_id + "\n";
	text += "refreshed " + std::to_string(state.refreshed) + "\n";
	for (const auto &entry : state.versions) {
		text += "version " + entry.version + (entry.is_withdrawn ? " withdrawn\n" : " enabled\n");
	}
	return text;
}

std::expected<PackageState, std::string> parse_state(const std::string_view text)
{
	PackageState state;
	detail::Lines lines{text};
	for (std::string_view line; lines.next(line);) {
		const auto word = detail::word_of(line);
		if (word == "application" && !line.empty()) {
			state.application_id = line;
		} else if (word == "refreshed") {
			const auto time = detail::number_of<std::int64_t>(line);
			if (!time) {
				return detail::Failure{lines.where() + ": refreshed without a time"};
			}
			state.refreshed = *time;
		} else if (word == "version") {
			const auto version = detail::word_of(line);
			if (version.empty() || (line != "enabled" && line != "withdrawn")) {
				return detail::Failure{lines.where() + ": a version line isn't VERSION enabled|withdrawn"};
			}
			state.versions.push_back({.version = std::string{version}, .is_withdrawn = line == "withdrawn"});
		} else {
			return detail::Failure{lines.where() + ": unknown \"" + std::string{word} + "\""};
		}
	}
	if (state.application_id.empty()) {
		return detail::Failure{"no application"};
	}
	return state;
}

std::string format_remote_files(const std::vector<RemoteFile> &files)
{
	std::string text;
	for (const auto &file : files) {
		text += "file " + file.id + " " + std::to_string(file.size) + " " + (file.sha256.empty() ? "-" : file.sha256) + " "
			+ file.name + "\n";
	}
	return text;
}

std::expected<std::vector<RemoteFile>, std::string> parse_remote_files(const std::string_view text)
{
	std::vector<RemoteFile> files;
	detail::Lines lines{text};
	for (std::string_view line; lines.next(line);) {
		const auto word = detail::word_of(line);
		const auto id = detail::word_of(line);
		const auto size = detail::number_of<std::uint64_t>(detail::word_of(line));
		const auto sha256 = detail::word_of(line);
		if (word != "file" || id.empty() || !size || sha256.empty() || line.empty()) {
			return detail::Failure{lines.where() + ": not \"file ID SIZE SHA256 NAME\""};
		}
		files.push_back({.id = std::string{id}, .size = *size, .sha256 = sha256 == "-" ? std::string{} : std::string{sha256},
			.name = std::string{line}});
	}
	return files;
}

std::string format_installed(const InstalledPackage &package)
{
	std::string text = "name " + package.name + "\nversion " + package.version + "\n";
	text += package.reason == Reason::EXPLICIT ? "reason explicit\n" : "reason dependency\n";
	text += "installed " + std::to_string(package.installed_at) + "\n";
	for (const auto &need : package.provides) {
		text += "provides " + to_text(need, true) + "\n";
	}
	for (const auto &need : package.needs) {
		text += "needs " + to_text(need) + "\n";
	}
	for (const auto &command : package.commands) {
		text += "command " + command + "\n";
	}
	if (!package.is_linked) {
		text += "links no\n";
	}
	if (!package.library_directory.empty()) {
		text += "library-directory " + package.library_directory + "\n";
	}
	for (const auto &file : package.files) {
		text += "file " + std::to_string(file.size) + " " + file.sha256 + (file.is_executable ? " x" : " -")
			+ (file.is_system ? "s " : " ") + file.path + "\n";
	}
	for (const auto &path : package.replaced) {
		text += "replaced " + path + "\n";
	}
	return text;
}

std::expected<InstalledPackage, std::string> parse_installed(const std::string_view text)
{
	InstalledPackage package;
	detail::Lines lines{text};
	for (std::string_view line; lines.next(line);) {
		const auto word = detail::word_of(line);
		if (word == "name") {
			package.name = line;
		} else if (word == "version") {
			package.version = line;
		} else if (word == "reason" && (line == "explicit" || line == "dependency")) {
			package.reason = line == "explicit" ? Reason::EXPLICIT : Reason::DEPENDENCY;
		} else if (word == "installed") {
			package.installed_at = detail::number_of<std::int64_t>(line).value_or(0);
		} else if (word == "provides" || word == "needs") {
			auto need = parse_need(line);
			if (!need) {
				return detail::Failure{lines.where() + ": " + need.error()};
			}
			(word == "provides" ? package.provides : package.needs).push_back(std::move(*need));
		} else if (word == "links") {
			package.is_linked = line != "no";
		} else if (word == "command" && !line.empty()) {
			package.commands.emplace_back(line);
		} else if (word == "library-directory" && !line.empty()) {
			package.library_directory = line;
		} else if (word == "file") {
			const auto size = detail::number_of<std::uint64_t>(detail::word_of(line));
			const auto sha256 = detail::word_of(line);
			const auto mark = detail::word_of(line);
			const bool is_system = mark.size() == 2 && mark[1] == 's';
			const auto executable = mark.substr(0, 1);
			if (!size || !is_sha256(sha256) || mark.size() > 2 || (mark.size() == 2 && !is_system)
				|| (executable != "x" && executable != "-")
				|| (is_system ? system_place_of(line) == SystemPlace::NONE : !is_safe_path(line))) {
				return detail::Failure{lines.where() + ": not \"file SIZE SHA256 x|-|xs|-s PATH\""};
			}
			package.files.push_back({.path = std::string{line}, .size = *size, .sha256 = std::string{sha256},
				.is_executable = executable == "x", .is_system = is_system});
		} else if (word == "replaced" && system_place_of(line) != SystemPlace::NONE) {
			package.replaced.emplace_back(line);
		} else {
			return detail::Failure{lines.where() + ": unknown \"" + std::string{word} + "\""};
		}
	}
	if (!is_package_name(package.name) || package.version.empty()) {
		return detail::Failure{"no name or version"};
	}
	return package;
}

} // namespace pkg
