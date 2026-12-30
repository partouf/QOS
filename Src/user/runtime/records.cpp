// Listing the system's records (qos/runtime/records.h)
#include "qos/runtime/records.h"

#include <algorithm>

namespace qos::runtime {

ModuleRecords modules()
{
	return ModuleRecords{0, 0xFFFFFFFF};
}

bool has_module(const std::string_view name)
{
	return std::ranges::any_of(modules(), [name](const ::modules::Module &module) { return module.name_view() == name; });
}

SymbolRecords exports(const ::modules::Module &module)
{
	return SymbolRecords{module.first_export, module.first_export + module.export_count};
}

} // namespace qos::runtime
