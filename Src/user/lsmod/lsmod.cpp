// lsmod: list the registered modules and their exports (QKernel's module
// modules): per module a line with its name and where it is ("(QKernel)"
// for QKernel's own, otherwise its address and size) and the number of
// exports, then one line per export with its Id, who may call it ("all";
// "0-2" for the programs of clearances 0 to 2 only; "modules" for MODULES_ONLY:
// no program) and its mangled name. With
// arguments only the modules named. Exits with 0, or 1 if a module named
// doesn't exist.
#include "qos/runtime/records.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace lsmod::detail {

// Who may call it: "modules" (MODULES_ONLY: no program), "all", or the
// clearances of the programs that may ("0-2": clearances 0 to 2, Docs/FileSys.txt)
std::string callers_of(const modules::Symbol &symbol)
{
	if ((symbol.flags & modules::MODULES_ONLY) != 0) {
		return "modules";
	}
	if (symbol.highest_clearance >= 9) {
		return "all";
	}
	return "0-" + std::to_string(symbol.highest_clearance);
}

// The module's line and its exports' lines
void list(const modules::Module &module)
{
	const auto plural = module.export_count == 1 ? "" : "s";
	if ((module.registry_flags & modules::QKERNEL) != 0) {
		qos::runtime::print("{} (QKernel), {} export{}\n", module.name_view(), module.export_count, plural);
	} else {
		qos::runtime::print("{} at 0x{:08X}, {} bytes, {} export{}\n", module.name_view(), module.base, module.size,
			module.export_count, plural);
	}
	for (const modules::Symbol &symbol : qos::runtime::exports(module)) {
		qos::runtime::print("  0x{:02X} {:<8} {}\n", symbol.id, callers_of(symbol), symbol.name_view());
	}
}

} // namespace lsmod::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	for (const modules::Module &module : qos::runtime::modules()) {
		if (arguments.empty() || std::ranges::contains(arguments, module.name_view())) {
			lsmod::detail::list(module);
		}
	}
	bool all_found = true;
	for (const std::string_view name : arguments) {
		const auto found = std::ranges::any_of(qos::runtime::modules(),
			[name](const modules::Module &module) { return module.name_view() == name; });
		if (!found) {
			qos::runtime::print(qos::runtime::stream::err(), "lsmod: no module {}\n", name);
			all_found = false;
		}
	}
	return all_found ? 0 : 1;
}
