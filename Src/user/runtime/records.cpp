// Listing the system's records (qos/runtime/records.h)
#include "qos/runtime/records.h"

namespace qos::runtime {

ModuleRecords modules()
{
	return ModuleRecords{0, 0xFFFFFFFF};
}

SymbolRecords exports(const ::modules::Module &module)
{
	return SymbolRecords{module.first_export, module.first_export + module.export_count};
}

} // namespace qos::runtime
