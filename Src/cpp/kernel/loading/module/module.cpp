// Ring 0 modules (see qos/kernel/module.h); a module's image (pages,
// copying, relocations) in detail/module_image
#include "qos/kernel/module.h"

#include "detail/module_image.h"

#include "qos/modules/programs.h"
#include "qos/kernel/elf.h"
#include "qos/kernel/frames.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/string.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

namespace qos::module::detail {

std::uintptr_t next_base = paging::MODULE_AREA_START;	// constant-initialised

// Whether [address, address + length) lies inside the module
bool inside(const Module &module, const void *address, const std::uint64_t length)
{
	const auto start = reinterpret_cast<std::uintptr_t>(address);
	return start >= module.base && std::uint64_t{start} + length <= std::uint64_t{module.base} + module.size;
}

bool valid_name_in_module(const Module &module, const module_api::Name &name, const std::uint32_t max)
{
	return name.length <= max && inside(module, name.data, name.length) && module_api::valid_name(name, max);
}

// Mangled parameters: 1 .. MAX_PARAMETERS letters, digits and '_'
bool valid_parameters(const Module &module, const module_api::Name &parameters)
{
	if (parameters.length == 0 || parameters.length > module_api::MAX_PARAMETERS
		|| !inside(module, parameters.data, parameters.length)) {
		return false;
	}
	for (std::uint32_t i = 0; i < parameters.length; ++i) {
		const char c = parameters.data[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
			return false;
		}
	}
	return true;
}

// Whether a signature is well formed: count <= MAX_WORDS, an IN_SIZE right
// after every IN_BUFFER, a TEXT right after every TEXT_SIZE and an
// OUT_SIZE right after every OUT_BUFFER (and nowhere else), NONE only
// after count
bool valid_signature(const module_api::Signature &signature)
{
	if (signature.count > module_api::MAX_WORDS) {
		return false;
	}
	for (std::uint32_t i = 0; i < module_api::MAX_WORDS; ++i) {
		const auto arg = signature.kinds[i];
		if (i >= signature.count) {
			if (arg != module_api::Arg::NONE) {
				return false;
			}
		} else if (arg == module_api::Arg::IN_BUFFER) {
			if (i + 1 >= signature.count || signature.kinds[i + 1] != module_api::Arg::IN_SIZE) {
				return false;
			}
		} else if (arg == module_api::Arg::IN_SIZE) {
			if (i == 0 || signature.kinds[i - 1] != module_api::Arg::IN_BUFFER) {
				return false;
			}
		} else if (arg == module_api::Arg::TEXT_SIZE) {
			if (i + 1 >= signature.count || signature.kinds[i + 1] != module_api::Arg::TEXT) {
				return false;
			}
		} else if (arg == module_api::Arg::TEXT) {
			if (i == 0 || signature.kinds[i - 1] != module_api::Arg::TEXT_SIZE) {
				return false;
			}
		} else if (arg == module_api::Arg::OUT_BUFFER) {
			if (i + 1 >= signature.count || signature.kinds[i + 1] != module_api::Arg::OUT_SIZE) {
				return false;
			}
		} else if (arg == module_api::Arg::OUT_SIZE) {
			if (i == 0 || signature.kinds[i - 1] != module_api::Arg::OUT_BUFFER) {
				return false;
			}
		} else if (arg != module_api::Arg::VALUE) {
			return false;
		}
	}
	return true;
}

} // namespace qos::module::detail

namespace qos::module {

QOS_CALL bool load(const void *image, const std::uint32_t size, Module &module, symbols::Unresolved &unresolved)
{
	unresolved.length = 0;
	const auto &header = *static_cast<const elf::Header *>(image);
	if (!elf::check_header(header, size, elf::TYPE_DYN)) {
		return false;
	}
	const auto *bytes = static_cast<const std::uint8_t *>(image);
	const auto *headers = reinterpret_cast<const elf::ProgramHeader *>(bytes + header.phoff);
	const auto reserved = detail::reserved_size(headers, header.phnum, size);
	if (reserved == 0 || header.entry >= reserved || detail::next_base + reserved > paging::MODULE_AREA_END) {
		return false;
	}

	const auto base = detail::next_base;
	detail::Arrays arrays;
	if (!detail::load_at(bytes, size, header, base, static_cast<std::uint32_t>(reserved), unresolved, arrays)) {
		detail::unmap_and_free(base, base + reserved);
		return false;
	}
	detail::next_base += reserved;
	module = Module{base, static_cast<std::uint32_t>(reserved), base + header.entry,
		base + arrays.constructors, static_cast<std::uint32_t>(arrays.constructors_size / sizeof(std::uintptr_t)),
		base + arrays.destructors, static_cast<std::uint32_t>(arrays.destructors_size / sizeof(std::uintptr_t)), false};
	return true;
}

QOS_CALL void construct(Module &module)
{
	using Function = void();
	const auto *functions = reinterpret_cast<const std::uintptr_t *>(module.constructors);
	for (std::uint32_t i = 0; i < module.constructor_count; ++i) {
		reinterpret_cast<Function *>(functions[i])();	// relocated: absolute addresses in the module
	}
	module.is_constructed = true;
}

QOS_CALL const module_api::ModuleInfo *describe(const Module &module)
{
	const auto *info = reinterpret_cast<const module_api::ModuleInfo *(*)()>(module.entry)();
	if (!detail::inside(module, info, sizeof(module_api::ModuleInfo)) || info->magic != module_api::MAGIC
		|| info->version != module_api::VERSION
		|| !detail::valid_name_in_module(module, info->name, module_api::MAX_MODULE_NAME)
		|| !detail::inside(module, info->exports, std::uint64_t{info->export_count} * sizeof(module_api::Export))
		|| (info->init != nullptr && !detail::inside(module, reinterpret_cast<const void *>(info->init), 1))) {
		return nullptr;
	}
	for (std::uint32_t i = 0; i < info->export_count; ++i) {
		const auto &item = info->exports[i];
		if (!detail::valid_name_in_module(module, item.name, module_api::MAX_EXPORT_NAME)
			|| !detail::valid_parameters(module, item.parameters) || !detail::valid_signature(item.signature)
			|| (item.flags & ~(module_api::MODULES_ONLY | module_api::CLEARANCE_LIMIT_BITS)) != 0
			|| ((item.flags & module_api::CLEARANCE_LIMIT_BITS) >> module_api::CLEARANCE_LIMIT_SHIFT) > ::programs::CLEARANCE_LOWEST + 1
			|| !detail::inside(module, reinterpret_cast<const void *>(item.invoke), 1)
			|| !detail::inside(module, reinterpret_cast<const void *>(item.address), 1)
			|| !detail::inside(module, item.address(), 1)) {
			return nullptr;
		}
		for (std::uint32_t j = 0; j < i; ++j) {
			if (info->exports[j].name.view() == item.name.view()
				&& info->exports[j].parameters.view() == item.parameters.view()) {
				return nullptr;	// each mangled name only once (overloads are fine)
			}
		}
	}
	return info;
}

QOS_CALL void unload(const Module &module)
{
	if (module.is_constructed) {
		using Function = void();
		const auto *functions = reinterpret_cast<const std::uintptr_t *>(module.destructors);
		for (std::uint32_t i = module.destructor_count; i-- != 0;) {
			reinterpret_cast<Function *>(functions[i])();
		}
	}
	detail::unmap_and_free(module.base, module.base + module.size);
}

} // namespace qos::module
