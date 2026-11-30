// lsmod: list the registered modules and their exports (QKernel's module
// modules): per module a line with its name and where it is ("(QKernel)"
// for QKernel's own, otherwise its address and size) and the number of
// exports, then one line per export with its Id, who may call it ("all",
// or "modules" for MODULES_ONLY: not programs) and its mangled name. With arguments only the modules
// named. Exits with the number of exports listed.
#include "qos/records.h"
#include "qos/stream.h"
#include "qos/user.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace lsmod::detail {

// The module's line and its exports' lines; the number of exports
std::uint32_t list(const modules::Module &module)
{
	const auto plural = module.export_count == 1 ? "" : "s";
	if ((module.flags & modules::QKERNEL) != 0) {
		qos::print("{} (QKernel), {} export{}\n", module.name_view(), module.export_count, plural);
	} else {
		qos::print("{} at 0x{:08X}, {} bytes, {} export{}\n", module.name_view(), module.base, module.size,
			module.export_count, plural);
	}
	std::uint32_t count = 0;
	for (const modules::Symbol &symbol : qos::user::exports(module)) {
		qos::print("  0x{:02X} {:<8} {}\n", symbol.id,
			(symbol.flags & modules::MODULES_ONLY) != 0 ? "modules" : "all", symbol.name_view());
		++count;
	}
	return count;
}

} // namespace lsmod::detail

int main()
{
	const auto arguments = qos::user::arguments();
	std::uint32_t count = 0;
	for (const modules::Module &module : qos::user::modules()) {
		if (arguments.empty() || std::ranges::contains(arguments, module.name_view())) {
			count += lsmod::detail::list(module);
		}
	}
	for (const std::string_view name : arguments) {
		const auto found = std::ranges::any_of(qos::user::modules(),
			[name](const modules::Module &module) { return module.name_view() == name; });
		if (!found) {
			qos::print(qos::stream::err(), "lsmod: no module {}\n", name);
		}
	}
	return static_cast<int>(count);
}
