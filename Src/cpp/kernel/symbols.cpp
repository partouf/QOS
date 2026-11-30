// The registry of symbols that modules export (see qos/symbols.h)
#include "qos/symbols.h"

#include <cstdint>
#include <string_view>

// Internal to this file
namespace qos::symbols::detail {

constexpr std::uint32_t MAX_MODULES = 32;

// Registered modules, in order; never removed
const module_api::ModuleInfo *modules[MAX_MODULES];
std::uint32_t module_count;

// Id -> export; an Id is the index, so Ids are handed out in order and
// never reused
struct Symbol {
	const module_api::ModuleInfo *module;
	const module_api::Export *item;
};
Symbol table[MAX_SYMBOLS];
std::uint32_t symbol_count;

const module_api::ModuleInfo *find_module(const std::string_view name)
{
	for (std::uint32_t i = 0; i < module_count; ++i) {
		if (modules[i]->name.view() == name) {
			return modules[i];
		}
	}
	return nullptr;
}

} // namespace qos::symbols::detail

using namespace qos::symbols::detail;

namespace qos::symbols {

// Export names are unique within a module (module::describe checks that),
// so with a unique module name every "module.export" is unique too: only
// the module name has to be compared.
QOS_CALL bool register_module(const module_api::ModuleInfo &info)
{
	if (find_module(info.name.view()) != nullptr || module_count == MAX_MODULES
		|| symbol_count + info.export_count > MAX_SYMBOLS) {
		return false;
	}
	modules[module_count++] = &info;
	for (std::uint32_t i = 0; i < info.export_count; ++i) {
		table[symbol_count++] = Symbol{&info, &info.exports[i]};
	}
	return true;
}

QOS_CALL Id lookup(const std::string_view full_name)
{
	const auto dot = full_name.find('.');
	if (dot == std::string_view::npos) {
		return NONE;
	}
	const auto module_name = full_name.substr(0, dot);
	const auto export_name = full_name.substr(dot + 1);
	for (Id id = 0; id < symbol_count; ++id) {
		if (table[id].module->name.view() == module_name && table[id].item->name.view() == export_name) {
			return id;
		}
	}
	return NONE;
}

QOS_CALL const module_api::Export *find(const Id id)
{
	return id < symbol_count ? table[id].item : nullptr;
}

QOS_CALL std::uint32_t count()
{
	return symbol_count;
}

} // namespace qos::symbols
