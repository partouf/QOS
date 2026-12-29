#pragma once

// What the running QOS has, for the resolver: its modules and the exports
// programs of some clearance may call (QKernel's module modules: the same
// list lsmod and probed show; QKernel checks the clearance when a program starts), and its shared libraries: lib/ on the QOS
// volume and the directories of etc/libpaths that aren't a package's
// (data/pkg/NAME/lib lines are pkg's own)

#include "resolver.h"

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pkg {

class RunningSystem : public SystemView {
public:
	RunningSystem();

	bool has_library(std::string_view name) const override;
	bool has_module(std::string_view name) const override;
	bool has_export(std::string_view name) const override;

private:
	std::set<std::string, std::less<>> modules_;
	std::set<std::string, std::less<>> exports_;
	std::vector<std::string> library_directories_;
};

} // namespace pkg
