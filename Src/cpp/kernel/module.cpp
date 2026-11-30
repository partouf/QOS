// Ring 0 modules (see qos/module.h)
#include "qos/module.h"
#include "qos/elf.h"
#include "qos/frames.h"
#include "qos/memory.h"
#include "qos/paging.h"

#include <cstdint>

// Internal to this file
namespace qos::module::detail {

using paging::PAGE_SIZE;

std::uintptr_t next_base = paging::MODULE_AREA_START;	// constant-initialised

std::uint64_t page_down(const std::uint64_t address) { return address & ~std::uint64_t{PAGE_SIZE - 1}; }
std::uint64_t page_up(const std::uint64_t address) { return page_down(address + PAGE_SIZE - 1); }

// Highest end of the PT_LOAD segments; 0 if two of them share a page or
// one doesn't fit the file
std::uint64_t span(const elf::ProgramHeader *headers, const std::uint32_t count, const std::uint32_t size)
{
	std::uint64_t end = 0;
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto &a = headers[i];
		if (a.type != elf::PT_LOAD || a.memsz == 0) {
			continue;
		}
		if (a.filesz > a.memsz || std::uint64_t{a.offset} + a.filesz > size) {
			return 0;
		}
		for (std::uint32_t j = 0; j < i; ++j) {
			const auto &b = headers[j];
			if (b.type == elf::PT_LOAD && b.memsz != 0
				&& page_down(a.vaddr) < page_up(std::uint64_t{b.vaddr} + b.memsz)
				&& page_down(b.vaddr) < page_up(std::uint64_t{a.vaddr} + a.memsz)) {
				return 0;	// pages shared: permissions would clash
			}
		}
		if (std::uint64_t{a.vaddr} + a.memsz > end) {
			end = std::uint64_t{a.vaddr} + a.memsz;
		}
	}
	return page_up(end);
}

// Map zeroed, writable kernel pages over [start, end)
bool map_zeroed(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = start; page < end; page += PAGE_SIZE) {
		const auto frame = frames::allocate();
		if (frame == 0 || !paging::map(page, frame, paging::WRITABLE)) {
			if (frame != 0) {
				frames::free(frame);
			}
			return false;
		}
		memset(reinterpret_cast<void *>(page), 0, PAGE_SIZE);
	}
	return true;
}

void unmap_and_free(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = start; page < end; page += PAGE_SIZE) {
		std::uintptr_t frame;
		if (paging::translate(page, frame)) {
			paging::unmap(page);
			frames::free(frame);
		}
	}
}

void make_read_only(const std::uintptr_t start, const std::uintptr_t end)
{
	for (std::uintptr_t page = page_down(start); page < end; page += PAGE_SIZE) {
		std::uintptr_t frame;
		if (paging::translate(page, frame)) {
			paging::map(page, frame, 0);	// kernel, read-only
		}
	}
}

// Apply the module's relocations; false if it isn't self-contained
bool relocate(const std::uintptr_t base, const std::uint32_t size, const elf::ProgramHeader &dynamic)
{
	if (std::uint64_t{dynamic.vaddr} + dynamic.memsz > size) {
		return false;
	}
	const auto *entry = reinterpret_cast<const elf::Dynamic *>(base + dynamic.vaddr);
	const auto count = dynamic.memsz / sizeof(elf::Dynamic);
	std::uint32_t rel = 0, rel_size = 0, rel_entry = sizeof(elf::Relocation);
	for (std::uint32_t i = 0; i < count && entry[i].tag != elf::DT_NULL; ++i) {
		switch (entry[i].tag) {
		case elf::DT_REL: rel = entry[i].value; break;
		case elf::DT_RELSZ: rel_size = entry[i].value; break;
		case elf::DT_RELENT: rel_entry = entry[i].value; break;
		case elf::DT_NEEDED:
		case elf::DT_INIT:
		case elf::DT_INIT_ARRAY:
		case elf::DT_JMPREL:
		case elf::DT_TEXTREL:
			return false;	// not self-contained
		default:
			break;
		}
	}
	if (rel_size == 0) {
		return true;
	}
	if (rel_entry != sizeof(elf::Relocation) || std::uint64_t{rel} + rel_size > size) {
		return false;
	}

	const auto *relocations = reinterpret_cast<const elf::Relocation *>(base + rel);
	for (std::uint32_t i = 0; i < rel_size / sizeof(elf::Relocation); ++i) {
		const auto &r = relocations[i];
		if (r.info != elf::R_386_RELATIVE || std::uint64_t{r.offset} + 4 > size) {
			return false;	// symbols or other types: not self-contained
		}
		*reinterpret_cast<std::uint32_t *>(base + r.offset) += base;
	}
	return true;
}

bool load_at(const std::uint8_t *image, const std::uint32_t size, const elf::Header &header,
	const std::uintptr_t base, const std::uint32_t span)
{
	const auto *headers = reinterpret_cast<const elf::ProgramHeader *>(image + header.phoff);
	const elf::ProgramHeader *dynamic = nullptr;

	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if (segment.type == elf::PT_DYNAMIC) {
			dynamic = &segment;
		}
		if (segment.type != elf::PT_LOAD || segment.memsz == 0) {
			continue;
		}
		const auto start = base + page_down(segment.vaddr);
		const auto end = base + page_up(std::uint64_t{segment.vaddr} + segment.memsz);
		if (!map_zeroed(start, end)) {
			return false;
		}
		memcpy(reinterpret_cast<void *>(base + segment.vaddr), image + segment.offset, segment.filesz);
	}

	if (dynamic != nullptr && !relocate(base, span, *dynamic)) {
		return false;
	}

	// only now drop write access: copying and relocating needed it
	for (std::uint32_t i = 0; i < header.phnum; ++i) {
		const auto &segment = headers[i];
		if ((segment.type == elf::PT_LOAD && (segment.flags & elf::PF_W) == 0)
			|| segment.type == elf::PT_GNU_RELRO) {
			make_read_only(base + segment.vaddr, base + segment.vaddr + segment.memsz);
		}
	}
	return true;
}

// Whether [address, address + length) lies inside the module
bool inside(const Module &module, const void *address, const std::uint64_t length)
{
	const auto start = reinterpret_cast<std::uintptr_t>(address);
	return start >= module.base && std::uint64_t{start} + length <= std::uint64_t{module.base} + module.size;
}

bool valid_name(const Module &module, const module_api::Name &name, const std::uint32_t max)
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

// Whether a signature is well formed: count <= MAX_WORDS, a LENGTH right
// after every USER_BUFFER, a TEXT right after every TEXT_SIZE and an
// OUT_SIZE right after every OUT_BUFFER (and nowhere else), NONE only
// after count
bool valid_signature(const module_api::Signature &signature)
{
	if (signature.count > module_api::MAX_WORDS) {
		return false;
	}
	for (std::uint32_t i = 0; i < module_api::MAX_WORDS; ++i) {
		const auto arg = signature.words[i];
		if (i >= signature.count) {
			if (arg != module_api::Arg::NONE) {
				return false;
			}
		} else if (arg == module_api::Arg::USER_BUFFER) {
			if (i + 1 >= signature.count || signature.words[i + 1] != module_api::Arg::LENGTH) {
				return false;
			}
		} else if (arg == module_api::Arg::LENGTH) {
			if (i == 0 || signature.words[i - 1] != module_api::Arg::USER_BUFFER) {
				return false;
			}
		} else if (arg == module_api::Arg::TEXT_SIZE) {
			if (i + 1 >= signature.count || signature.words[i + 1] != module_api::Arg::TEXT) {
				return false;
			}
		} else if (arg == module_api::Arg::TEXT) {
			if (i == 0 || signature.words[i - 1] != module_api::Arg::TEXT_SIZE) {
				return false;
			}
		} else if (arg == module_api::Arg::OUT_BUFFER) {
			if (i + 1 >= signature.count || signature.words[i + 1] != module_api::Arg::OUT_SIZE) {
				return false;
			}
		} else if (arg == module_api::Arg::OUT_SIZE) {
			if (i == 0 || signature.words[i - 1] != module_api::Arg::OUT_BUFFER) {
				return false;
			}
		} else if (arg != module_api::Arg::VALUE) {
			return false;
		}
	}
	return true;
}

} // namespace qos::module::detail

using namespace qos::module::detail;

namespace qos::module {

QOS_CALL bool load(const void *image, const std::uint32_t size, Module &module)
{
	const auto &header = *static_cast<const elf::Header *>(image);
	if (!elf::check_header(header, size, elf::TYPE_DYN)) {
		return false;
	}
	const auto *bytes = static_cast<const std::uint8_t *>(image);
	const auto *headers = reinterpret_cast<const elf::ProgramHeader *>(bytes + header.phoff);
	const auto reserved = span(headers, header.phnum, size);
	if (reserved == 0 || header.entry >= reserved || next_base + reserved > paging::MODULE_AREA_END) {
		return false;
	}

	const auto base = next_base;
	if (!load_at(bytes, size, header, base, static_cast<std::uint32_t>(reserved))) {
		unmap_and_free(base, base + reserved);
		return false;
	}
	next_base += reserved;
	module = Module{base, static_cast<std::uint32_t>(reserved), base + header.entry};
	return true;
}

QOS_CALL const module_api::ModuleInfo *describe(const Module &module)
{
	const auto *info = reinterpret_cast<const module_api::ModuleInfo *(*)()>(module.entry)();
	if (!inside(module, info, sizeof(module_api::ModuleInfo)) || info->magic != module_api::MAGIC
		|| info->version != module_api::VERSION
		|| !valid_name(module, info->name, module_api::MAX_MODULE_NAME)
		|| !inside(module, info->exports, std::uint64_t{info->export_count} * sizeof(module_api::Export))
		|| (info->init != nullptr && !inside(module, reinterpret_cast<const void *>(info->init), 1))) {
		return nullptr;
	}
	for (std::uint32_t i = 0; i < info->export_count; ++i) {
		const auto &item = info->exports[i];
		if (!valid_name(module, item.name, module_api::MAX_EXPORT_NAME)
			|| !valid_parameters(module, item.parameters) || !valid_signature(item.signature)
			|| !inside(module, reinterpret_cast<const void *>(item.invoke), 1)) {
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
	unmap_and_free(module.base, module.base + module.size);
}

} // namespace qos::module
