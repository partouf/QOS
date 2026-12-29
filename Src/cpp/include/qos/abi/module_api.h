#pragma once

// What a ring 0 module looks like: it exports functions that user programs
// and other modules call. The kernel side (registry, load flow, calls,
// trampolines) is described in qos/kernel/symbols.h.
//
// A module describes itself with one ModuleInfo: its name and a
// table of exports. Its ELF entry point, qos_module(), returns a pointer to
// it; the loader calls that once, right after relocating the module.
//
// Exports are plain C++ functions with the normal System V calling
// convention: no special types, no QOS_CALL. export_function<f>("name")
// derives everything the kernel needs from f's type at compile time:
//   - the signature: what each argument is, so the kernel can check it
//     before f runs (std::uint32_t, int, an enum of the module's, ... =
//     VALUE; a std::span or std::string_view = a pointer + length that must
//     lie in the caller's user memory; any other type doesn't compile)
//   - the parameter part of f's Itanium-mangled name ("jj"), exactly as
//     g++ writes it, so the kernel knows the export's full mangled name
//   - invoke(): a small function generated in the module that takes the
//     kernel's checked copy of the arguments as 32-bit words, turns them
//     back into f's parameter types and calls f the normal C++ way. The
//     kernel only ever calls invoke(), never f directly.
//
// Example module (Src/modules/testmod/test_module.cpp):
//
//   #include "qos/abi/module_api.h"
//
//   namespace testmod::detail {
//
//   // testmod.add(a, b) -> a + b
//   std::uint32_t add(std::uint32_t a, std::uint32_t b)
//   {
//       return a + b;
//   }
//
//   // testmod.checksum(data) -> sum of the bytes. The kernel has already
//   // checked that data lies in the caller's user memory.
//   std::uint32_t checksum(std::span<const std::byte> data)
//   {
//       std::uint32_t sum = 0;
//       for (const auto byte : data) {
//           sum += std::to_integer<std::uint32_t>(byte);
//       }
//       return sum;
//   }
//
//   constexpr qos::module_api::Export EXPORTS[] = {
//       qos::module_api::export_function<add>("add"),
//       qos::module_api::export_function<checksum>("checksum"),
//   };
//
//   } // namespace testmod::detail
//
//   QOS_MODULE("testmod", testmod::detail::EXPORTS, nullptr);
//
// A symbol is identified by its full Itanium-mangled name, the name a C++
// program uses for the function testmod::add: _ZN7testmod3addEjj, built
// from the module's name ("testmod"), the export's name ("add") and the
// parameters ("jj"). The module's name always comes from ModuleInfo, so a
// module can only ever export into its own namespace. Overloads are
// separate symbols (add(int, int) would be _ZN7testmod3addEii).
//
// Everything here is constexpr: ModuleInfo and the export table end up in
// the module's read-only data (RELRO after relocation), so not even the
// module itself can change its exports once loaded. Names are Names (text
// plus length, both fixed at compile time), so matching them never needs
// strlen.

#include "qos/qos.h"
#include "qos/abi/boot_info.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace qos {
class SpinLock;	// qos/spinlock.h
}

namespace qos::module_api {

// A name with its length, both fixed at compile time: a Name can only be
// made at compile time (consteval), from a string literal or from text
// generated there (the mangled parameters), so its length is always right
// and nothing ever has to count characters at run time. Our own type
// rather than std::string_view, because ModuleInfo / Export are the
// contract between separately built modules and the kernel, so their
// layout must not depend on the library.
struct Name {
	const char *data;
	std::uint32_t length;

	template <std::uint32_t N>
	consteval Name(const char (&text)[N]) : data{text}, length{N - 1}
	{
	}

	consteval Name(const char *text, const std::uint32_t text_length) : data{text}, length{text_length}
	{
	}

	constexpr std::string_view view() const { return {data, length}; }
};

// Layout version of ModuleInfo / Export, checked by the loader
constexpr std::uint32_t VERSION = 7;
constexpr std::uint32_t MAGIC = 0x444F4D51;	// "QMOD" in memory

// The most argument words an export can take (a span or string_view takes two)
constexpr std::uint32_t MAX_WORDS = 8;

// What each argument word is, so the kernel can check it before the export runs
enum class Arg : std::uint8_t {
	NONE = 0,	// unused: the signature ends here
	VALUE,		// any value of a Word, passed as is
	IN_BUFFER,	// a buffer the export reads (std::span<const char>,
			// std::span<const std::byte>): its pointer into the
			// caller's user memory, then...
	IN_SIZE,	// ...its size in bytes
	TEXT_SIZE,	// a std::string_view: its size in bytes, then...
	TEXT,		// ...its pointer into the caller's user memory
	OUT_BUFFER,	// a std::span<char> or std::span<std::byte>: its pointer
			// into user memory the caller may write (the export fills
			// it), then...
	OUT_SIZE,	// ...its size in bytes
};

struct Signature {
	Arg kinds[MAX_WORDS];	// what each argument word is
	std::uint8_t count;	// argument words used
};

// An argument word: 32 bits in 32-bit code, 64 in the 64-bit image (whose
// programs and modules are all 64-bit, Docs/LongMode.md)
using Word = std::uintptr_t;

// What the kernel calls: the checked copy of the arguments, one Word
// each (Signature::count of them), returns the export's result (0 for void)
using Invoker = Word (*)(const Word *words);

// The address of the exported function itself, for callers in ring 0
// (other modules, the kernel), which call it directly with the System V
// convention. A function rather than a value because a function's address
// can't be turned into a pointer in a constant expression.
using Address = const void *(*)();

// Export::flags
// Callable by modules and the kernel only: programs can't import it,
// LOOKUP doesn't find it for them and INT 0x81 refuses it (e.g. raw disk
// access, which would bypass the file system's rules)
constexpr std::uint32_t MODULES_ONLY = 1u << 0;
// Export::flags bits 8-11: the highest clearance (programs::CLEARANCE_SYSTEM 0 ...
// CLEARANCE_LOWEST 9) whose programs may call it through INT 0x81, plus 1; 0:
// every clearance. Checked at every call (the trampolines are shared: any
// program can reach any export's); a program of a higher clearance number is
// ended (usermode::SIGNAL_SYSTEM_CALL). Modules call each other directly,
// unchecked.
constexpr std::uint32_t CLEARANCE_LIMIT_SHIFT = 8;
constexpr std::uint32_t CLEARANCE_LIMIT_BITS = 0xFu << CLEARANCE_LIMIT_SHIFT;
constexpr std::uint32_t up_to_clearance(const std::uint32_t clearance)
{
	return (clearance + 1) << CLEARANCE_LIMIT_SHIFT & CLEARANCE_LIMIT_BITS;
}

struct Export {
	Name name;		// without the module name: "add"
	Name parameters;	// Itanium-mangled parameter types: "jj"
	Signature signature;
	std::uint32_t flags;	// MODULES_ONLY
	Invoker invoke;		// for programs (INT 0x81): checked argument words
	Address address;	// for modules and the kernel: the function itself
};

// What the kernel hands a module's init(), read-only. The pointers stay
// valid while the module is loaded, so a module may keep them.
struct Environment {
	// The files stage 2 loaded at boot (BootInfo::files): path, address,
	// size. Their memory is the kernel's (below 4MB, in every address
	// space), readable in ring 0.
	const BootFile *files;
	std::uint32_t file_count;
	// The lock of COM1 (qos/kernel/serial_port.h), shared with QKernel's
	// copy of the screen output: held while sending to the port. The one
	// thing here that is written to.
	SpinLock *serial_port_lock;
	// The boot disk in memory (BootInfo::ram_disk_*: memdisk), mapped
	// writable in the kernel area; nullptr and 0 for a real disk. The
	// module fs reads its files from it, and the module ata leaves the
	// disks alone.
	std::uint8_t *ram_disk;
	std::uint32_t ram_disk_sectors;
};

struct ModuleInfo {
	std::uint32_t magic;		// MAGIC
	std::uint32_t version;		// VERSION
	Name name;			// unique module name: "testmod"
	const Export *exports;
	std::uint32_t export_count;
	// Optional, runs once in ring 0 before the exports are registered
	// (so before any program can call one); 0 = success, anything else
	// refuses the module
	std::uint32_t (*init)(const Environment &environment);
};

// Name rules, checked at compile time (QOS_MODULE, export_function) and
// again by the kernel: always lowercase, i.e. lowercase letters, digits
// and '_', starting with a letter, 1 .. MAX_*_NAME characters. A module's
// file on disk has the same name as the module ("testmod").
constexpr std::uint32_t MAX_MODULE_NAME = 15;	// "testmod"
constexpr std::uint32_t MAX_EXPORT_NAME = 15;	// "checksum"
constexpr std::uint32_t MAX_PARAMETERS = 128;	// mangled: "jj"; at most 8 words of parameters

constexpr bool valid_name(const Name name, const std::uint32_t max)
{
	if (name.length == 0 || name.length > max || name.data[0] < 'a' || name.data[0] > 'z') {
		return false;
	}
	for (std::uint32_t i = 0; i < name.length; ++i) {
		const char c = name.data[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
			return false;
		}
	}
	return true;
}

// Not constexpr on purpose: calling one at compile time is an error whose
// message names the broken rule
void module_name_must_be_lowercase();	// [a-z][a-z0-9_]*, at most MAX_MODULE_NAME
void export_name_must_be_lowercase();	// [a-z][a-z0-9_]*, at most MAX_EXPORT_NAME

consteval Name module_name(const Name name)
{
	if (!valid_name(name, MAX_MODULE_NAME)) {
		module_name_must_be_lowercase();
	}
	return name;
}

} // namespace qos::module_api

// Parameter<T> and Function<F>: what export_function and mangled_name
// derive from F's type
#include "qos/abi/detail/module_api_function.h"

namespace qos::module_api {

// A function's whole Itanium-mangled name, as the kernel's symbol table
// has it: "_ZN8channels4showENS_8TerminalE" for channels::show. For ring 0
// code that looks an export up by name (QKernel calls channels, fs, ata,
// ...): derived from the declaration with the same code as the export's
// own name, so the two can't disagree when a parameter's type changes.
struct MangledName {
	char text[192];
	std::uint32_t length;

	constexpr std::string_view view() const { return {text, length}; }
};

template <auto F>
consteval MangledName mangled_name()
{
	MangledName result{};
	const auto append = [&](const std::string_view part) {
		for (const char c : part) {
			result.text[result.length++] = c;
		}
	};
	// a source name: its length, then it
	const auto source_name = [&](const std::string_view part) {
		char digits[4] = {};
		std::uint32_t count = 0;
		for (auto value = part.size(); value > 0; value /= 10) {
			digits[count++] = static_cast<char>('0' + value % 10);
		}
		while (count > 0) {
			result.text[result.length++] = digits[--count];
		}
		append(part);
	};
	const auto qualified = detail::function_name<F>();
	const auto module = detail::namespace_of(qualified);
	append("_ZN");
	source_name(module);
	source_name(qualified.substr(module.size() + 2));
	append("E");
	append(std::string_view{detail::Function<F>::MANGLED.text, detail::Function<F>::MANGLED.length});
	return result;
}

// An Export for function F under name: signature and invoker derived from
// F's type at compile time
template <auto F>
consteval Export export_function(const Name name, const std::uint32_t flags = 0)
{
	if (!valid_name(name, MAX_EXPORT_NAME)) {
		export_name_must_be_lowercase();
	}
	return Export{name, Name{detail::Function<F>::MANGLED.text, detail::Function<F>::MANGLED.length},
		detail::Function<F>::signature(), flags, &detail::Function<F>::invoke, &detail::Function<F>::address};
}

} // namespace qos::module_api

// Defines the module's entry point, qos_module(), returning its ModuleInfo.
// Use once per module, at file scope.
#define QOS_MODULE(NAME, EXPORTS, INIT)                                                            \
	extern "C" const qos::module_api::ModuleInfo *qos_module()                               \
	{                                                                                         \
		static constexpr qos::module_api::ModuleInfo info{                                \
			qos::module_api::MAGIC, qos::module_api::VERSION,                       \
			qos::module_api::module_name(NAME),                                     \
			EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), INIT};                   \
		return &info;                                                                    \
	}
