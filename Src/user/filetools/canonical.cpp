#include "canonical.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <algorithm>
#include <cstdint>

namespace filetools::detail {

constexpr std::uint32_t MOST_LINKS = 40;	// as Linux

std::string target_of(const std::string_view link, const std::uint64_t size)
{
	std::string target(size, '\0');
	return fs::target(link, target) == size ? target : std::string{};
}

} // namespace filetools::detail

namespace filetools {

std::string canonical(const std::string_view path)
{
	std::string rest{path};
	std::string done;	// canonical, up to rest
	std::uint32_t links = 0;
	while (!rest.empty()) {
		const auto end = std::min(rest.find('/'), rest.size());
		const auto part = rest.substr(0, end);
		rest.erase(0, end + 1);
		const auto prefix = done.empty() ? done : done + "/";
		fs::Entry entry;
		std::string name;
		if (!fs::status(prefix + part, entry, name)) {
			return prefix + part + (rest.empty() ? "" : "/") + rest;
		}
		if (entry.type != fs::Type::LINK) {
			done = prefix + (name.empty() ? part : name);
			continue;
		}
		const auto target = detail::target_of(prefix + part, entry.size);
		if (target.empty() || ++links > detail::MOST_LINKS) {
			return std::string{path};
		}
		const auto leads_to = qos::runtime::paths::fs_path(target.starts_with('/') ? target : "/" + prefix + target);
		rest = leads_to + (rest.empty() || leads_to.empty() ? "" : "/") + rest;
		done.clear();
	}
	return done;
}

} // namespace filetools
