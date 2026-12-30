// What the running QOS has (see running_system.h)
#include "running_system.h"
#include "files.h"
#include "layout.h"

#include "qos/modules/fs.h"
#include "qos/modules/modules.h"
#include "qos/runtime/records.h"

#include <iterator>
#include <string_view>

namespace pkg {

namespace running_system_detail {

// What this pkg can that earlier ones couldn't, among the exports: a package
// that needs one ({"export": "pkg:..."}) is held back by an earlier pkg.
// removes_dropped_files: an upgrade removes a system file the new version
// hasn't, also one that replaced the image's, before it installs the others
constexpr std::string_view ABILITIES[] = {"pkg:removes_dropped_files"};

} // namespace running_system_detail

RunningSystem::RunningSystem()
{
	exports_.insert(std::begin(running_system_detail::ABILITIES), std::end(running_system_detail::ABILITIES));
	for (const ::modules::Module &module : qos::runtime::modules()) {
		modules_.emplace(module.name_view());
		for (const ::modules::Symbol &symbol : qos::runtime::exports(module)) {
			if ((symbol.flags & ::modules::MODULES_ONLY) == 0) {
				exports_.emplace(symbol.name_view());
			}
		}
	}
	library_directories_.emplace_back(layout::SYSTEM_LIBRARIES);
	for (const auto &directory : layout::library_path_lines()) {
		if (!directory.starts_with(layout::PACKAGES_ROOT)) {
			library_directories_.push_back(directory);
		}
	}
}

bool RunningSystem::has_library(const std::string_view name) const
{
	for (const auto &directory : library_directories_) {
		if (fs::exists(directory + "/" + std::string{name})) {
			return true;
		}
	}
	return false;
}

bool RunningSystem::has_module(const std::string_view name) const
{
	return modules_.contains(name);
}

bool RunningSystem::has_export(const std::string_view name) const
{
	return exports_.contains(name);
}

} // namespace pkg
