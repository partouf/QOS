// Debian's relationship fields (see dependencies.h)
#include "dependencies.h"
#include "debian_versions.h"
#include "stanzas.h"

#include <algorithm>

namespace pkg::ubuntu::detail {

std::string_view trimmed(std::string_view text)
{
	const auto is_blank = [](const char c) { return c == ' ' || c == '\n' || c == '\t'; };
	while (!text.empty() && is_blank(text.front())) {
		text.remove_prefix(1);
	}
	while (!text.empty() && is_blank(text.back())) {
		text.remove_suffix(1);
	}
	return text;
}

Relation relation_in(const std::string_view text)
{
	const auto open = text.find('(');
	auto name = trimmed(text.substr(0, open));
	name = name.substr(0, name.find_first_of(": ["));
	Relation relation{.name = name, .relation = {}, .version = {}};
	if (open != std::string_view::npos) {
		const auto inside = trimmed(text.substr(open + 1, text.find(')', open) - open - 1));
		const auto version = std::min(inside.find_first_not_of("<>="), inside.size());
		relation.relation = inside.substr(0, version);
		relation.version = trimmed(inside.substr(version));
	}
	return relation;
}

// use(part) for each part of text between separators, without the blanks around it
template <typename Use>
void for_each_part(const std::string_view text, const char separator, Use use)
{
	for (std::size_t at = 0; at < text.size();) {
		const auto end = std::min(text.find(separator, at), text.size());
		if (const auto part = trimmed(text.substr(at, end - at)); !part.empty()) {
			use(part);
		}
		at = end + 1;
	}
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

std::vector<Alternatives> relations_in(const std::string_view field)
{
	std::vector<Alternatives> all;
	detail::for_each_part(field, ',', [&all](const std::string_view group) {
		auto &alternatives = all.emplace_back();
		detail::for_each_part(group, '|',
			[&alternatives](const std::string_view one) { alternatives.push_back(detail::relation_in(one)); });
	});
	return all;
}

bool is_met_by(const Relation &relation, const std::string_view version)
{
	if (relation.relation.empty()) {
		return true;
	}
	const auto order = compare_debian_versions(version, relation.version);
	return relation.relation == "<<" ? order < 0
		: relation.relation == "<=" ? order <= 0
		: relation.relation == "=" ? order == 0
		: relation.relation == ">=" ? order >= 0
		: order > 0;
}

std::vector<Alternatives> needs_of(const std::string_view stanza)
{
	auto needs = relations_in(field(stanza, "Pre-Depends"));
	for (auto &alternatives : relations_in(field(stanza, "Depends"))) {
		needs.push_back(std::move(alternatives));
	}
	return needs;
}

} // namespace pkg::ubuntu
