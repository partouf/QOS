// The registry of symbols that modules export (see qos/kernel/symbols.h)
#include "qos/kernel/symbols.h"
#include "qos/idt.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/program.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/usermode.h"
#include "qos/modules/programs.h"
#include "qos/abi/syscall.h"
#include "qos/vga.h"

#include <array>
#include <cstdint>
#include <string_view>

extern "C" char MODULE_CALL_ENTRY[];	// syscall.inc

// Internal to this file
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

// Check the copied argument words against the signature: every
// IN_BUFFER + IN_SIZE and TEXT_SIZE + TEXT (a std::string_view) must lie
// in the caller's user pages, OUT_BUFFER + OUT_SIZE (a std::span<char>) in
// pages the caller may write. An empty one (size 0) refers to no memory:
// nothing to check, whatever its address (nullptr)
bool check_arguments(const module_api::Signature &signature, const module_api::Word *words)
{
	for (std::uint32_t i = 0; i < signature.count; ++i) {
#if defined(__x86_64__)
		// (a size the checks below would cut to 32 bits: refused)
		const bool is_size = signature.kinds[i] == module_api::Arg::IN_SIZE || signature.kinds[i] == module_api::Arg::TEXT_SIZE
			|| signature.kinds[i] == module_api::Arg::OUT_SIZE;
		if (is_size && words[i] > 0xFFFFFFFF) {
			return false;
		}
#endif
		if (signature.kinds[i] == module_api::Arg::IN_BUFFER && words[i + 1] != 0
			&& !qos::paging::user_readable(words[i], words[i + 1])) {
			return false;
		}
		if (signature.kinds[i] == module_api::Arg::TEXT_SIZE && words[i] != 0
			&& !qos::paging::user_readable(words[i + 1], words[i])) {
			return false;
		}
		if (signature.kinds[i] == module_api::Arg::OUT_BUFFER && words[i + 1] != 0
			&& !qos::paging::user_writable(words[i], words[i + 1])) {
			return false;
		}
	}
	return true;
}

// A program of a group above the export's limit called it (any program can
// reach any trampoline, or INT 0x81 itself): one line, and the program
// ends as for a fault, with SIGNAL_SYSTEM_CALL
[[noreturn]] void end_refused(const qos::program::Program &program, const qos::symbols::Id id, const std::uint32_t highest)
{
	const auto &symbol = symbols_by_id[id];
	{
		const qos::screen::Line line;
		vga_print("program 0x");
		vga_printhex(program.number, 8);
		vga_print(" (group ");
		vga_printhex(program.group, 1);
		vga_print(") may not call ");
		vga_print(symbol.module->name.view());
		vga_print("::");
		vga_print(symbol.item->name.view());
		vga_print(" (groups 0 to ");
		vga_printhex(highest, 1);
		vga_println("): ended");
	}
	qos::usermode::exit(qos::usermode::ENDED_BY + qos::usermode::SIGNAL_SYSTEM_CALL);
}

#if defined(__x86_64__)
// Whether the signature's word i is the first of two that are one argument (a
// span: buffer then size; a string_view: size then text)
bool is_pair_start(const module_api::Signature &signature, const std::uint32_t i)
{
	const auto kind = signature.kinds[i];
	return kind == module_api::Arg::IN_BUFFER || kind == module_api::Arg::TEXT_SIZE || kind == module_api::Arg::OUT_BUFFER;
}

// The argument words of a 64-bit program's call, where System V put them:
// the integer registers RDI..R9 in order, then the stack above the
// trampoline's return address; a two-word argument takes two registers, or,
// when fewer are left, two stack words (a later one-word argument may still
// take the register left). Copied, so only the copy is checked and used.
bool collect_words(const qos::syscall::Frame &frame, const module_api::Signature &signature, module_api::Word *words)
{
	module_api::Word on_stack[module_api::MAX_WORDS];
	std::uint32_t stack_words = 0;
	std::uint32_t next_register = 0;
	bool is_from_stack[module_api::MAX_WORDS] = {};
	for (std::uint32_t i = 0; i < signature.count; ++i) {
		const std::uint32_t needed = is_pair_start(signature, i) ? 2 : 1;
		const bool in_registers = next_register + needed <= qos::syscall::REGISTER_WORDS;
		for (std::uint32_t k = 0; k < needed && i + k < signature.count; ++k) {
			if (in_registers) {
				words[i + k] = qos::syscall::register_word(frame, next_register++);
			} else {
				is_from_stack[i + k] = true;
				++stack_words;
			}
		}
		i += needed - 1;
	}
	if (stack_words != 0) {
		const std::uintptr_t arguments = qos::syscall::user_stack(frame) + sizeof(std::uintptr_t);
		if (!qos::paging::user_readable(arguments, stack_words * sizeof(module_api::Word))) {
			return false;
		}
		memcpy(on_stack, reinterpret_cast<const void *>(arguments), stack_words * sizeof(module_api::Word));
		for (std::uint32_t i = 0, k = 0; i < signature.count; ++i) {
			if (is_from_stack[i]) {
				words[i] = on_stack[k++];
			}
		}
	}
	return true;
}
#endif

std::uintptr_t module_call(const qos::syscall::Frame &frame)
{
	constexpr std::uint32_t RING_MASK = 3;
	if ((frame.cs & RING_MASK) == 0) {
		return qos::syscall::ERROR;	// from ring 0: no user stack to read
	}
	qos::usermode::end_if_asked(frame.cs);	// END: on its own core, at its next call
	const auto *item = qos::symbols::find(qos::syscall::number_or_result(frame));
	if (item == nullptr || qos::symbols::is_modules_only(qos::syscall::number_or_result(frame))) {
		return qos::syscall::ERROR;
	}
	const auto *program = qos::program::current();
	const auto highest = qos::symbols::highest_group(qos::syscall::number_or_result(frame));
	if (program != nullptr && program->group > highest) {
		end_refused(*program, qos::syscall::number_or_result(frame), highest);
	}
	const auto &signature = item->signature;
#if defined(__x86_64__)
	module_api::Word words[module_api::MAX_WORDS];
	if (!collect_words(frame, signature, words)) {
		return qos::syscall::ERROR;
	}
#else
	// The arguments start just above the trampoline's return address. They
	// are copied first: from here on only the copy is checked and used.
	const std::uintptr_t arguments = qos::syscall::user_stack(frame) + sizeof(std::uintptr_t);
	module_api::Word words[module_api::MAX_WORDS];
	if (!qos::paging::user_readable(arguments, signature.count * sizeof(module_api::Word))) {
		return qos::syscall::ERROR;
	}
	memcpy(words, reinterpret_cast<const void *>(arguments), signature.count * sizeof(words[0]));
#endif
	if (!check_arguments(signature, words)) {
		return qos::syscall::ERROR;
	}
	return item->invoke(words);
}

// A name's length as Itanium writes it (decimal, no leading zeros),
// appended at out[at] (at most 3 digits: names and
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

using namespace qos::symbols::detail;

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
	memcpy(&trampoline_page.bytes[AT], code, LENGTH);
	return RETURN_WITH_ZERO;
}
#endif

QOS_CALL bool can_register(const module_api::ModuleInfo &info)
{
	return find_module(info.name.view()) == nullptr && module_count != MAX_MODULES
		&& symbol_count + info.export_count <= MAX_SYMBOLS;
}

QOS_CALL bool register_module(const module_api::ModuleInfo &info, const std::uintptr_t base, const std::uint32_t size)
{
	if (!can_register(info)) {
		return false;
	}
	registered_modules[module_count++] = RegisteredModule{&info, base, size, symbol_count};
	for (std::uint32_t i = 0; i < info.export_count; ++i) {
		const Id id = symbol_count++;
		symbols_by_id[id] = Symbol{&info, &info.exports[i], info.exports[i].address()};
		const auto code = make_trampoline(id);
		memcpy(&trampoline_page.bytes[id * TRAMPOLINE_SIZE], code.data(), code.size());
	}
	return true;
}

QOS_CALL Id lookup(const std::string_view mangled)
{
	std::string_view module_name, export_name, parameters;
	if (!split_mangled(mangled, module_name, export_name, parameters)) {
		return NONE;
	}
	for (Id id = 0; id < symbol_count; ++id) {
		const auto &symbol = symbols_by_id[id];
		if (symbol.module->name.view() == module_name && symbol.item->name.view() == export_name
			&& symbol.item->parameters.view() == parameters) {
			return id;
		}
	}
	return NONE;
}

QOS_CALL const module_api::Export *find(const Id id)
{
	return id < symbol_count ? symbols_by_id[id].item : nullptr;
}

QOS_CALL const void *function(const Id id)
{
	return id < symbol_count ? symbols_by_id[id].function : nullptr;
}

QOS_CALL bool is_modules_only(const Id id)
{
	return id < symbol_count && (symbols_by_id[id].item->flags & module_api::MODULES_ONLY) != 0;
}

QOS_CALL std::uint32_t highest_group(const Id id)
{
	const auto limit = id < symbol_count
		? (symbols_by_id[id].item->flags & module_api::GROUP_LIMIT_BITS) >> module_api::GROUP_LIMIT_SHIFT : 0;
	return limit == 0 ? ::programs::GROUP_LOWEST : limit - 1;
}

QOS_CALL std::uint32_t count()
{
	return symbol_count;
}

QOS_CALL bool module(const std::uint32_t index, ModuleView &view)
{
	if (index >= module_count) {
		return false;
	}
	const auto &module = registered_modules[index];
	view = ModuleView{module.info, module.base, module.size, module.first};
	return true;
}

QOS_CALL std::uint32_t module_of(const Id id)
{
	for (std::uint32_t m = 0; m < module_count; ++m) {
		if (id >= registered_modules[m].first && id - registered_modules[m].first < registered_modules[m].info->export_count) {
			return m;
		}
	}
	return NONE;
}

QOS_CALL std::uint32_t mangled_name(const Id id, char (&out)[MAX_MANGLED_NAME])
{
	if (id >= symbol_count) {
		return 0;
	}
	const auto &module = *symbols_by_id[id].module;
	const auto &item = *symbols_by_id[id].item;
	std::uint32_t at = 0;
	const auto put = [&out, &at](const std::string_view text) {
		memcpy(out + at, text.data(), text.size());
		at += text.size();
	};
	put("_ZN");
	put_length(out, at, module.name.length);
	put(module.name.view());
	put_length(out, at, item.name.length);
	put(item.name.view());
	put("E");
	put(item.parameters.view());
	return at;
}

QOS_CALL void print()
{
	for (std::uint32_t m = 0; m < module_count; ++m) {
		const auto &module = *registered_modules[m].info;
		vga_print(module.name.view());
		vga_println(":");
		for (Id id = 0; id < symbol_count; ++id) {
			if (symbols_by_id[id].module != &module) {
				continue;
			}
			const auto &item = *symbols_by_id[id].item;
			vga_print("  0x");
			vga_printhex(id, 2);
			vga_print(" _ZN");
			print_length(module.name.length);
			vga_print(module.name.view());
			print_length(item.name.length);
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
	memset(trampoline_page.bytes, INT3, sizeof(trampoline_page.bytes));
}

QOS_CALL bool map_trampolines()
{
	if (paging::is_mapped(TRAMPOLINES)) {
		return false;
	}
	return paging::map(TRAMPOLINES, frames::frame_at(reinterpret_cast<std::uintptr_t>(&trampoline_page)),
		paging::USER | paging::SHARED);
}

} // namespace qos::symbols

QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame)
{
	qos::syscall::number_or_result(*frame) = module_call(*frame);
	qos::usermode::end_if_asked(frame->cs);	// asked meanwhile (END_VECTOR found it in the kernel): before ring 3 again
}
