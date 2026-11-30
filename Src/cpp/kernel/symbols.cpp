// The registry of symbols that modules export (see qos/symbols.h)
#include "qos/symbols.h"
#include "qos/idt.h"
#include "qos/paging.h"
#include "qos/syscall.h"

#include <cstdint>
#include <string_view>

extern "C" char MODULE_CALL_ENTRY[];	// syscall.inc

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

// Check the copied argument words against the signature: every
// USER_BUFFER + LENGTH must lie in the caller's user pages
bool check_arguments(const module_api::Signature &signature, const std::uint32_t *words)
{
	for (std::uint32_t i = 0; i < signature.count; ++i) {
		if (signature.words[i] == module_api::Arg::USER_BUFFER
			&& !qos::paging::user_readable(words[i], words[i + 1])) {
			return false;
		}
	}
	return true;
}

std::uint32_t module_call(const qos::syscall::Frame &frame)
{
	constexpr std::uint32_t RING_MASK = 3;
	if ((frame.cs & RING_MASK) == 0) {
		return qos::syscall::ERROR;	// from ring 0: no user stack to read
	}
	const auto *item = qos::symbols::find(frame.eax);
	if (item == nullptr) {
		return qos::syscall::ERROR;
	}
	// The arguments start just above the trampoline's return address. They
	// are copied first: from here on only the copy is checked and used.
	const auto &signature = item->signature;
	const std::uintptr_t arguments = frame.user_esp + 4;
	std::uint32_t words[module_api::MAX_WORDS];
	if (!qos::paging::user_readable(arguments, signature.count * 4)) {
		return qos::syscall::ERROR;
	}
	for (std::uint32_t i = 0; i < signature.count; ++i) {
		words[i] = reinterpret_cast<const std::uint32_t *>(arguments)[i];
	}
	if (!check_arguments(signature, words)) {
		return qos::syscall::ERROR;
	}
	return item->invoke(words);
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

QOS_CALL void init()
{
	constexpr std::uint8_t DPL_USER = 3;
	idt::set_gate(CALL_VECTOR, MODULE_CALL_ENTRY, DPL_USER);
}

} // namespace qos::symbols

QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame)
{
	frame->eax = module_call(*frame);
}
