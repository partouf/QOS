// What the running QOS has (see running_system.h)
#include "running_system.h"
#include "files.h"
#include "layout.h"

#include "qos/modules/fs.h"
#include "qos/modules/modules.h"
#include "qos/runtime/program.h"
#include "qos/runtime/records.h"

namespace pkg {

RunningSystem::RunningSystem()
{
	const auto group = qos::runtime::group();
	for (const ::modules::Module &module : qos::runtime::modules()) {
		modules_.emplace(module.name_view());
		for (const ::modules::Symbol &symbol : qos::runtime::exports(module)) {
			if ((symbol.flags & ::modules::MODULES_ONLY) == 0 && symbol.highest_group >= group) {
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
