#pragma once

// The interface of QKernel's module modules (Src/cpp/kernel/modules/modules_module.cpp,
// kernel side qos/kernel/modules.h): the registered modules and their
// exports, for listing (bin/lsmod). Plain C++: it needs nothing from QOS.
// Open to programs (link against Output/libmodules.so) and modules.
//
// Modules are numbered 0, 1, ... in the order they were registered
// (QKernel's own first, then the loaded ones); an export is listed by its Id. Modules are never removed and Ids
// never change, so a number stays valid. A module's exports have the Ids
// first_export .. first_export + export_count - 1.
//
//   modules::Module module;
//   for (std::uint32_t index = 0; modules::module(index, module); ++index) {
//       modules::Symbol symbol;
//       for (std::uint32_t id = module.first_export; id < module.first_export + module.export_count; ++id) {
//           modules::symbol(id, symbol);	// symbol.name_view(): "_ZN7testmod3addEjj"
//       }
//   }
//
// Programs use qos::runtime::modules() and qos::runtime::exports(module)
// (qos/runtime/records.h).

#include <cstdint>
#include <span>
#include <string_view>

namespace modules {

// Module::registry_flags
constexpr std::uint32_t QKERNEL = 1u << 0;	// part of QKernel itself (no address of its own)

struct Module {
	std::uint32_t index;
	std::uint32_t registry_flags;	// QKERNEL
	std::uint32_t base;		// where it was loaded (64-bit image: sign-extended, the top 2GB); 0 for QKernel's own
	std::uint32_t size;		// bytes reserved there (whole pages)
	std::uint32_t first_export;	// the Id of its first export
	std::uint32_t export_count;
	std::uint32_t name_length;
	char name[32];

	constexpr std::string_view name_view() const
	{
		return {name, name_length < sizeof(name) ? name_length : sizeof(name)};
	}
};
static_assert(sizeof(Module) == 60);

// Symbol::flags
constexpr std::uint32_t MODULES_ONLY = 1u << 0;	// programs can't call it

struct Symbol {
	std::uint32_t id;
	std::uint32_t module;		// its module's index
	std::uint32_t flags;		// MODULES_ONLY
	std::uint32_t highest_clearance;	// programs of clearances 0 to this one may call it (9: all)
	std::uint32_t name_length;
	char name[172];			// the full mangled name, "_ZN7testmod3addEjj"

	constexpr std::string_view name_view() const
	{
		return {name, name_length < sizeof(name) ? name_length : sizeof(name)};
	}
};
static_assert(sizeof(Symbol) == 192);

// modules::module(index, out) -> fills a Module (out must be exactly
// sizeof(Module) bytes); false past the last module. Call the overload
// below.
[[nodiscard]] bool module(std::uint32_t index, std::span<char> out);

// modules::symbol(id, out) -> fills a Symbol (out exactly sizeof(Symbol)
// bytes); false if there is no export with that Id
[[nodiscard]] bool symbol(std::uint32_t id, std::span<char> out);

[[nodiscard]] inline bool module(const std::uint32_t index, Module &module)
{
	return modules::module(index, std::span<char>{reinterpret_cast<char *>(&module), sizeof(module)});
}

[[nodiscard]] inline bool symbol(const std::uint32_t id, Symbol &symbol)
{
	return modules::symbol(id, std::span<char>{reinterpret_cast<char *>(&symbol), sizeof(symbol)});
}

} // namespace modules
