// Ubuntu's package lists (see package_list.h)
#include "package_list.h"
#include "debian_versions.h"
#include "stanzas.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

namespace pkg::ubuntu::detail {

constexpr std::array<std::string_view, 14> KEPT_FIELDS = {"Package", "Architecture", "Version", "Multi-Arch", "Provides",
	"Pre-Depends", "Depends", "Conflicts", "Breaks", "Installed-Size", "Filename", "Size", "SHA256", "Description"};

char lower(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool contains(const std::string_view text, const std::string_view wanted)
{
	return !std::ranges::search(text, wanted, {}, lower, lower).empty();
}

// Where the equals of name are in packages, which are in name's order
std::ranges::subrange<std::vector<PackageList::Package>::const_iterator> named(const std::vector<PackageList::Package> &packages,
	const std::string_view name)
{
	return std::ranges::equal_range(packages, name, {}, &PackageList::Package::name);
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

void ListFilter::add_line(const std::string_view line)
{
	if (line.empty()) {
		is_kept_ = false;
		kept_ += '\n';
		return;
	}
	if (line.front() != ' ' && line.front() != '\t') {
		is_kept_ = std::ranges::contains(detail::KEPT_FIELDS, line.substr(0, line.find(':')));
	}
	if (is_kept_) {
		kept_ += line;
		kept_ += '\n';
	}
}

void ListFilter::add(std::string_view piece)
{
	while (true) {
		const auto newline = piece.find('\n');
		if (newline == std::string_view::npos) {
			line_ += piece;
			return;
		}
		if (line_.empty()) {
			add_line(piece.substr(0, newline));
		} else {
			line_ += piece.substr(0, newline);
			add_line(line_);
			line_.clear();
		}
		piece.remove_prefix(newline + 1);
	}
}

void ListFilter::finish()
{
	if (!line_.empty()) {
		add_line(line_);
		line_.clear();
	}
}

std::string ListFilter::take()
{
	return std::exchange(kept_, {});
}

PackageList::PackageList(std::vector<std::string> lists)
	: lists_{std::move(lists)}
{
	for (const std::string_view list : lists_) {
		for (std::size_t at = 0; at < list.size();) {
			const auto stanza = next_stanza(list, at);
			if (const auto name = field(stanza, "Package"); !name.empty()) {
				packages_.push_back({.name = name, .stanza = stanza});
			}
		}
	}
	// of equal names the newest first, the others dropped
	std::ranges::sort(packages_, [](const Package &a, const Package &b) {
		return a.name != b.name ? a.name < b.name
			: compare_debian_versions(field(a.stanza, "Version"), field(b.stanza, "Version")) == std::strong_ordering::greater;
	});
	const auto older = std::ranges::unique(packages_, {}, &Package::name);
	packages_.erase(older.begin(), older.end());
	for (const auto &package : packages_) {
		for (const auto &alternatives : relations_in(field(package.stanza, "Provides"))) {
			for (const auto &provided : alternatives) {
				provided_.push_back({.name = provided.name, .stanza = package.stanza});
			}
		}
	}
	std::ranges::stable_sort(provided_, {}, &Package::name);
}

std::string_view PackageList::find(const std::string_view name) const
{
	const auto found = detail::named(packages_, name);
	return found.empty() ? std::string_view{} : found.front().stanza;
}

std::vector<PackageList::Package> PackageList::providers_of(const std::string_view name) const
{
	std::vector<Package> providers;
	for (const auto &provided : detail::named(provided_, name)) {
		providers.push_back({.name = field(provided.stanza, "Package"), .stanza = provided.stanza});
	}
	return providers;
}

std::vector<PackageList::Package> PackageList::search(const std::string_view text) const
{
	std::vector<Package> found;
	for (const auto &package : packages_) {
		if (detail::contains(package.name, text) || detail::contains(field(package.stanza, "Description"), text)) {
			found.push_back(package);
		}
	}
	std::ranges::stable_sort(found, {}, [text](const Package &package) {
		return package.name == text ? 0 : detail::contains(package.name, text) ? 1 : 2;
	});
	return found;
}

} // namespace pkg::ubuntu
