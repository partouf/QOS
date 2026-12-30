// Paths in Ubuntu's root (see rooted_paths.h)
#include "rooted_paths.h"

#include <algorithm>
#include <array>
#include <vector>

namespace pkg::ubuntu::paths::detail {

constexpr std::array<std::string_view, 6> IN_USR = {"bin", "sbin", "lib", "lib32", "lib64", "libx32"};

using Parts = std::vector<std::string_view>;

// path's parts put behind those there; false if it leads out of the root
bool follow(Parts &parts, std::string_view path)
{
	while (!path.empty()) {
		const auto end = std::min(path.find('/'), path.size());
		const auto part = path.substr(0, end);
		path.remove_prefix(std::min(end + 1, path.size()));
		if (part == "..") {
			if (parts.empty()) {
				return false;
			}
			parts.pop_back();
		} else if (!part.empty() && part != ".") {
			parts.push_back(part);
		}
	}
	return true;
}

void merge_usr(Parts &parts)
{
	if (parts.size() > 1 && std::ranges::contains(IN_USR, parts.front())) {
		parts.insert(parts.begin(), "usr");
	}
}

std::string joined(const Parts &parts)
{
	std::string path;
	for (const auto part : parts) {
		path += (path.empty() ? "" : "/") + std::string{part};
	}
	return path;
}

} // namespace pkg::ubuntu::paths::detail

namespace pkg::ubuntu::paths {

std::optional<std::string> from_root(std::string_view path)
{
	if (path.starts_with("./")) {
		path.remove_prefix(2);
	}
	if (path.empty() || path.contains("//") || ("/" + std::string{path} + "/").contains("/../")) {
		return std::nullopt;
	}
	detail::Parts parts;
	detail::follow(parts, path);
	detail::merge_usr(parts);
	return detail::joined(parts);
}

std::optional<std::string> link_target(const std::string_view link, const std::string_view target)
{
	detail::Parts directory;
	detail::follow(directory, link);
	directory.pop_back();
	detail::Parts goal = target.starts_with('/') ? detail::Parts{} : directory;
	if (target.empty() || !detail::follow(goal, target)) {
		return std::nullopt;
	}
	const auto before = goal.size();
	detail::merge_usr(goal);
	if (!target.starts_with('/') && goal.size() == before) {
		return std::string{target};
	}
	const auto [from, to] = std::ranges::mismatch(directory, goal);
	std::string relative;
	for (auto part = from; part != directory.end(); ++part) {
		relative += "../";
	}
	relative += detail::joined({to, goal.end()});
	if (relative.ends_with('/')) {
		relative.pop_back();
	}
	return relative.empty() ? "." : relative;
}

} // namespace pkg::ubuntu::paths
