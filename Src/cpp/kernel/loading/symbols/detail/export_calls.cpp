// A program's call of a module export (see export_calls.h)
#include "export_calls.h"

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

namespace qos::symbols::detail {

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

// A program of a clearance above the export's limit called it (any program can
// reach any trampoline, or INT 0x81 itself): one line, and the program
// ends as for a fault, with SIGNAL_SYSTEM_CALL
[[noreturn]] void end_refused(const qos::program::Program &program, const qos::symbols::Id id, const std::uint32_t highest)
{
	qos::symbols::ModuleView module{};
	qos::symbols::module(qos::symbols::module_of(id), module);
	const auto *item = qos::symbols::find(id);
	{
		const qos::screen::Line line;
		vga_print("program 0x");
		vga_printhex(program.number, 8);
		vga_print(" has clearance ");
		vga_printhex(program.clearance, 1);
		vga_print(", ");
		vga_print(module.info->name.view());
		vga_print("::");
		vga_print(item->name.view());
		vga_print(" requires clearance ");
		vga_printhex(highest, 1);
		vga_println(": ended");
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
	const auto highest = qos::symbols::highest_clearance(qos::syscall::number_or_result(frame));
	if (program != nullptr && program->clearance > highest) {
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

} // namespace qos::symbols::detail
