// QKernel's module modules: the registered modules and their exports, for
// listing (interface qos/modules/modules.h). Open to programs (through
// INT 0x81, with the usual checks of their buffers). compile.sh makes its
// import library Output/libmodules.so from QKernel's objects.
#include "qos/kernel/modules.h"
#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/modules.h"
#include "qos/kernel/symbols.h"

#include <cstdint>
#include <span>

static_assert(qos::symbols::MAX_MANGLED_NAME <= sizeof(modules::Symbol::name));
static_assert(modules::MODULES_ONLY == qos::module_api::MODULES_ONLY);

bool modules::module(const std::uint32_t index, const std::span<char> out)
{
	qos::symbols::ModuleView view;
	if (out.size() != sizeof(Module) || !qos::symbols::module(index, view)) {
		return false;
	}
	Module result{};
	result.index = index;
	result.registry_flags = view.base == 0 ? QKERNEL : 0;
	result.base = static_cast<std::uint32_t>(view.base);	// the top 2GB in long mode: sign-extended
	result.size = view.size;
	result.first_export = view.first;
	result.export_count = view.info->export_count;
	result.name_length = view.info->name.length;
	memcpy(result.name, view.info->name.data,
		result.name_length < sizeof(result.name) ? result.name_length : sizeof(result.name));
	memcpy(out.data(), &result, sizeof(result));	// the caller's buffer need not be aligned
	return true;
}

bool modules::symbol(const std::uint32_t id, const std::span<char> out)
{
	char name[qos::symbols::MAX_MANGLED_NAME];
	const auto length = qos::symbols::mangled_name(id, name);
	if (out.size() != sizeof(Symbol) || length == 0) {
		return false;
	}
	Symbol result{};
	result.id = id;
	result.module = qos::symbols::module_of(id);
	result.flags = qos::symbols::is_modules_only(id) ? MODULES_ONLY : 0;
	result.highest_clearance = qos::symbols::highest_clearance(id);
	result.name_length = length;
	memcpy(result.name, name, length);
	memcpy(out.data(), &result, sizeof(result));
	return true;
}

namespace modules::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(modules::module)>("module"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(modules::symbol)>("symbol"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("modules"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace modules::detail

namespace qos::modules {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::modules::detail::INFO);
}

} // namespace qos::modules
