// The registry of symbols that modules export (see qos/kernel/symbols.h); a
// program's call of an export in detail/export_calls
#include "detail/export_calls.h"

#include "qos/kernel/symbols.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/usermode.h"
#include "qos/modules/programs.h"
#include "qos/abi/syscall.h"
#include "qos/vga.h"

#include <array>
#include <cstdint>
#include <string_view>

extern "C" char MODULE_CALL_ENTRY[];	// syscall.inc

namespace qos::symbols::detail {

constexpr std::uint32_t MAX_MODULES = 48;

// Registered modules, in order; never removed
struct RegisteredModule {
	const module_api::ModuleInfo *info;
	std::uintptr_t base;	// where it was loaded, 0 for QKernel's own
	std::uint32_t size;
	Id first;		// its exports are Ids first .. first + export_count - 1
};
RegisteredModule registered_modules[MAX_MODULES];
std::uint32_t module_count;

// Id -> export; an Id is the index, so Ids are handed out in order and
// never reused
struct Symbol {
	const module_api::ModuleInfo *module;
	const module_api::Export *item;
	const void *function;	// item->address(), asked once
};
Symbol symbols_by_id[MAX_SYMBOLS];
std::uint32_t symbol_count;

const module_api::ModuleInfo *find_module(const std::string_view name)
{
	for (std::uint32_t i = 0; i < module_count; ++i) {
		if (registered_modules[i].info->name.view() == name) {
			return registered_modules[i].info;
		}
	}
	return nullptr;
}

// The trampolines, symbol Id at Id * TRAMPOLINE_SIZE. In QKernel's .bss,
// so its physical address is its address (the first 4MB is mapped 1:1).
struct alignas(qos::paging::PAGE_SIZE) TrampolinePage {
	std::uint8_t bytes[qos::paging::PAGE_SIZE];
};
TrampolinePage trampoline_page;

// parameter parts are shorter than 1000)
void put_length(char *out, std::uint32_t &at, const std::uint32_t length)
{
	if (length >= 10) {
		put_length(out, at, length / 10);
	}
	out[at++] = static_cast<char>('0' + length % 10);
}

void print_length(const std::uint32_t length)
{
	if (length >= 10) {
		print_length(length / 10);
	}
	vga_putchar(static_cast<char>('0' + length % 10));
}

// Take a <length><name> from the front of text (Itanium <source-name>):
// decimal length without leading zeros, then that many characters
bool take_source_name(std::string_view &text, std::string_view &name)
{
	std::uint32_t length = 0, digits = 0;
	while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9' && digits < 3) {
		length = length * 10 + static_cast<std::uint32_t>(text[digits] - '0');
		++digits;
	}
	if (digits == 0 || text[0] == '0' || length > text.size() - digits) {
		return false;
	}
	name = text.substr(digits, length);
	text.remove_prefix(digits + length);
	return true;
}

// Split _ZN<module><export>E<parameters> into its three parts
bool split_mangled(std::string_view mangled, std::string_view &module_name, std::string_view &export_name,
	std::string_view &parameters)
{
	constexpr std::string_view PREFIX = "_ZN";
	if (!mangled.starts_with(PREFIX)) {
		return false;
	}
	mangled.remove_prefix(PREFIX.size());
	if (!take_source_name(mangled, module_name) || !take_source_name(mangled, export_name)
		|| !mangled.starts_with('E')) {
		return false;
	}
	parameters = mangled.substr(1);
	return true;
}

using Trampoline = std::array<std::uint8_t, TRAMPOLINE_SIZE>;

// mov eax, <Id>; int 0x81; ret
constexpr Trampoline TRAMPOLINE_TEMPLATE = {
	0xB8, 0x00, 0x00, 0x00, 0x00,	// mov eax, imm32 (filled in)
	0xCD, CALL_VECTOR,		// int 0x81
	0xC3,				// ret
};
constexpr std::uint32_t TRAMPOLINE_ID_OFFSET = 1;	// where the imm32 goes

// The trampoline for symbol id: the template with id filled in (little-endian)
constexpr Trampoline make_trampoline(const Id id)
{
	Trampoline code = TRAMPOLINE_TEMPLATE;
	for (std::uint32_t i = 0; i < 4; ++i) {
		code[TRAMPOLINE_ID_OFFSET + i] = static_cast<std::uint8_t>(id >> (8 * i));
	}
	return code;
}
static_assert(make_trampoline(0x12345678) == Trampoline{0xB8, 0x78, 0x56, 0x34, 0x12, 0xCD, 0x81, 0xC3});

} // namespace qos::symbols::detail


namespace qos::symbols {

// Mangled names are unique within a module (module::describe checks
// export name + parameters), so with a unique module name every full
// mangled name is unique too: only the module name has to be compared.
#if defined(__x86_64__)
QOS_CALL std::uintptr_t return_with_zero_to(const Id id)
{
	constexpr std::uint32_t AT = RETURN_WITH_ZERO - TRAMPOLINES;
	constexpr std::uint32_t LENGTH = 7;	// 31 FF (xor edi, edi), E9 rel32 (jmp)
	const auto distance = static_cast<std::uint32_t>(trampoline_address(id) - (RETURN_WITH_ZERO + LENGTH));
	const std::uint8_t code[LENGTH] = {0x31, 0xFF, 0xE9, static_cast<std::uint8_t>(distance),
		static_cast<std::uint8_t>(distance >> 8), static_cast<std::uint8_t>(distance >> 16),
		static_cast<std::uint8_t>(distance >> 24)};
	memcpy(&detail::trampoline_page.bytes[AT], code, LENGTH);
	return RETURN_WITH_ZERO;
}
#endif

QOS_CALL bool can_register(const module_api::ModuleInfo &info)
{
	return detail::find_module(info.name.view()) == nullptr && detail::module_count != detail::MAX_MODULES
		&& detail::symbol_count + info.export_count <= MAX_SYMBOLS;
}

QOS_CALL bool register_module(const module_api::ModuleInfo &info, const std::uintptr_t base, const std::uint32_t size)
{
	if (!can_register(info)) {
		return false;
	}
	detail::registered_modules[detail::module_count++] = detail::RegisteredModule{&info, base, size, detail::symbol_count};
	for (std::uint32_t i = 0; i < info.export_count; ++i) {
		const Id id = detail::symbol_count++;
		detail::symbols_by_id[id] = detail::Symbol{&info, &info.exports[i], info.exports[i].address()};
		const auto code = detail::make_trampoline(id);
		memcpy(&detail::trampoline_page.bytes[id * TRAMPOLINE_SIZE], code.data(), code.size());
	}
	return true;
}

QOS_CALL Id lookup(const std::string_view mangled)
{
	std::string_view module_name, export_name, parameters;
	if (!detail::split_mangled(mangled, module_name, export_name, parameters)) {
		return NONE;
	}
	for (Id id = 0; id < detail::symbol_count; ++id) {
		const auto &symbol = detail::symbols_by_id[id];
		if (symbol.module->name.view() == module_name && symbol.item->name.view() == export_name
			&& symbol.item->parameters.view() == parameters) {
			return id;
		}
	}
	return NONE;
}

QOS_CALL const module_api::Export *find(const Id id)
{
	return id < detail::symbol_count ? detail::symbols_by_id[id].item : nullptr;
}

QOS_CALL const void *function(const Id id)
{
	return id < detail::symbol_count ? detail::symbols_by_id[id].function : nullptr;
}

QOS_CALL bool is_modules_only(const Id id)
{
	return id < detail::symbol_count && (detail::symbols_by_id[id].item->flags & module_api::MODULES_ONLY) != 0;
}

QOS_CALL std::uint32_t highest_clearance(const Id id)
{
	const auto limit = id < detail::symbol_count
		? (detail::symbols_by_id[id].item->flags & module_api::CLEARANCE_LIMIT_BITS) >> module_api::CLEARANCE_LIMIT_SHIFT : 0;
	return limit == 0 ? ::programs::CLEARANCE_LOWEST : limit - 1;
}

QOS_CALL std::uint32_t count()
{
	return detail::symbol_count;
}

QOS_CALL bool module(const std::uint32_t index, ModuleView &view)
{
	if (index >= detail::module_count) {
		return false;
	}
	const auto &module = detail::registered_modules[index];
	view = ModuleView{module.info, module.base, module.size, module.first};
	return true;
}

QOS_CALL std::uint32_t module_of(const Id id)
{
	for (std::uint32_t m = 0; m < detail::module_count; ++m) {
		if (id >= detail::registered_modules[m].first && id - detail::registered_modules[m].first < detail::registered_modules[m].info->export_count) {
			return m;
		}
	}
	return NONE;
}

QOS_CALL std::uint32_t mangled_name(const Id id, char (&out)[MAX_MANGLED_NAME])
{
	if (id >= detail::symbol_count) {
		return 0;
	}
	const auto &module = *detail::symbols_by_id[id].module;
	const auto &item = *detail::symbols_by_id[id].item;
	std::uint32_t at = 0;
	const auto put = [&out, &at](const std::string_view text) {
		memcpy(out + at, text.data(), text.size());
		at += text.size();
	};
	put("_ZN");
	detail::put_length(out, at, module.name.length);
	put(module.name.view());
	detail::put_length(out, at, item.name.length);
	put(item.name.view());
	put("E");
	put(item.parameters.view());
	return at;
}

QOS_CALL void print()
{
	for (std::uint32_t m = 0; m < detail::module_count; ++m) {
		const auto &module = *detail::registered_modules[m].info;
		vga_print(module.name.view());
		vga_println(":");
		for (Id id = 0; id < detail::symbol_count; ++id) {
			if (detail::symbols_by_id[id].module != &module) {
				continue;
			}
			const auto &item = *detail::symbols_by_id[id].item;
			vga_print("  0x");
			vga_printhex(id, 2);
			vga_print(" _ZN");
			detail::print_length(module.name.length);
			vga_print(module.name.view());
			detail::print_length(item.name.length);
			vga_print(item.name.view());
			vga_putchar('E');
			vga_println(item.parameters.view());
		}
	}
}

QOS_CALL void init()
{
	constexpr std::uint8_t DPL_USER = 3;
	idt::set_gate(CALL_VECTOR, MODULE_CALL_ENTRY, DPL_USER);
	constexpr std::uint8_t INT3 = 0xCC;
	memset(detail::trampoline_page.bytes, INT3, sizeof(detail::trampoline_page.bytes));
}

QOS_CALL bool map_trampolines()
{
	if (paging::is_mapped(TRAMPOLINES)) {
		return false;
	}
	return paging::map(TRAMPOLINES, paging::image_frame(&detail::trampoline_page),
		paging::USER | paging::SHARED);
}

} // namespace qos::symbols

QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame)
{
	qos::syscall::number_or_result(*frame) = qos::symbols::detail::module_call(*frame);
	qos::usermode::end_if_asked(frame->cs);	// asked meanwhile (END_VECTOR found it in the kernel): before ring 3 again
	qos::program_alarm::go_on();
}

