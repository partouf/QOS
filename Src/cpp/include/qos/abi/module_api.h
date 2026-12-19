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
constexpr std::uint32_t VERSION = 7;	// 7: Export::flags' group limit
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
// Export::flags bits 8-11: the highest group (programs::GROUP_SYSTEM 0 ...
// GROUP_LOWEST 9) whose programs may call it through INT 0x81, plus 1; 0:
// every group. Checked at every call (the trampolines are shared: any
// program can reach any export's); a program of a higher group number is
// ended (usermode::SIGNAL_SYSTEM_CALL). Modules call each other directly,
// unchecked.
constexpr std::uint32_t GROUP_LIMIT_SHIFT = 8;
constexpr std::uint32_t GROUP_LIMIT_BITS = 0xFu << GROUP_LIMIT_SHIFT;
constexpr std::uint32_t up_to_group(const std::uint32_t group)
{
	return (group + 1) << GROUP_LIMIT_SHIFT & GROUP_LIMIT_BITS;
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

namespace detail {

// Itanium mangling of the built-in types exports may take; empty for any
// other type (enums: their names, below)
template <typename T>
consteval std::string_view builtin_code()
{
	if constexpr (std::is_same_v<T, bool>) { return "b"; }
	else if constexpr (std::is_same_v<T, char>) { return "c"; }
	else if constexpr (std::is_same_v<T, signed char>) { return "a"; }
	else if constexpr (std::is_same_v<T, unsigned char>) { return "h"; }
	else if constexpr (std::is_same_v<T, short>) { return "s"; }
	else if constexpr (std::is_same_v<T, unsigned short>) { return "t"; }
	else if constexpr (std::is_same_v<T, int>) { return "i"; }
	else if constexpr (std::is_same_v<T, unsigned int>) { return "j"; }
	else if constexpr (std::is_same_v<T, long>) { return "l"; }
	else if constexpr (std::is_same_v<T, unsigned long>) { return "m"; }
	else { return {}; }
}

// A template argument's qualified name as g++ writes it in
// __PRETTY_FUNCTION__: "... [with T = netsockets::Socket; ...]" gives
// "netsockets::Socket" for marker "T = " (no <meta> in QKernel's
// freestanding build, so no reflection)
consteval std::string_view template_argument(const std::string_view pretty, const std::string_view marker)
{
	const auto start = pretty.find(marker) + marker.size();
	const auto end = pretty.find_first_of(";]", start);
	return pretty.substr(start, end - start);
}

// "netsockets::Socket" for the type netsockets::Socket
template <typename T>
consteval std::string_view type_name()
{
	return template_argument(__PRETTY_FUNCTION__, "T = ");
}

// "netsockets::close" for the function netsockets::close
template <auto F>
consteval std::string_view function_name()
{
	return template_argument(__PRETTY_FUNCTION__, "F = ");
}

// The namespace of a qualified name: "netsockets" for "netsockets::close"
consteval std::string_view namespace_of(const std::string_view qualified)
{
	const auto last = qualified.rfind("::");
	return last == std::string_view::npos ? std::string_view{} : qualified.substr(0, last);
}

// Not constexpr: calling it in a constant expression is the compile error
// for an enum parameter declared neither in the module's namespace nor in
// one other namespace of one level (its mangled name would need the whole
// path)
void export_enum_must_be_declared_in_the_module_namespace();

// Class types in a mangled name: the first time written out, after that a
// substitution (S_, S0_, S1_, ...) of the candidate the type became. Every
// name (and qualified type) written out becomes a candidate, in order; in
// _ZN<module><export>E... candidate 0 (S_) is the module's namespace (a
// module is always exactly one namespace). Parts are shared: span<char>
// and span<std::byte> both use the candidate "std::span" (the template),
// so whichever comes second writes S<n>_I...E for it. The candidates:
//   std::string_view  St17basic_string_view I c St11char_traits I c E E
//                     -> basic_string_view, char_traits, char_traits<char>,
//                        basic_string_view<char, char_traits<char>>
//   std::span<char>   St4span I c Lj4294967295E E (dynamic extent, size_t =
//                     unsigned int; in 64-bit code Lm18446744073709551615E,
//                     size_t = unsigned long) -> span, span<char, ...>
//   std::span<const char>  St4span I Kc Lj4294967295E E
//                     -> span, const char, span<const char, ...>
//   std::span<std::byte>  St4span I St4byte Lj4294967295E E
//                     -> span, std::byte, span<std::byte, ...>
//   std::span<const std::byte>  St4span I K St4byte Lj4294967295E E
//                     -> span, std::byte, const std::byte, span<const std::byte, ...>
//   an enum of the module, e.g. netsockets::Socket  N S_ 6Socket E
//                     -> the enum (its name tells enums apart)
//   void *            Pv -> void * (a pointer type is a candidate, its
//                        builtin pointee isn't)
enum class Candidate : std::uint8_t {
	MODULE,			// candidate 0 (S_)
	BASIC_STRING_VIEW,
	CHAR_TRAITS,
	CHAR_TRAITS_CHAR,
	STRING_VIEW,
	SPAN,
	CONST_CHAR,
	SPAN_CHAR,
	SPAN_CONST_CHAR,
	BYTE,
	CONST_BYTE,
	SPAN_BYTE,
	SPAN_CONST_BYTE,
	ENUMERATION,		// with its qualified name
	NAMESPACE,		// another one than the module's (an enum's), with its name
	VOID_POINTER,
};
// std::dynamic_extent as g++ writes it: (std::size_t) -1 with std::size_t's code
constexpr std::string_view DYNAMIC_EXTENT = sizeof(std::size_t) == 8 ? "Lm18446744073709551615E" : "Lj4294967295E";

// A candidate: its kind, and for an enum or a namespace its name
struct CandidateKey {
	Candidate kind = Candidate::MODULE;
	std::string_view name = {};

	constexpr bool operator==(const CandidateKey &) const = default;
};

// How one parameter type maps to argument words
template <typename T>
struct Parameter {
	static_assert(!builtin_code<T>().empty(),
		"export parameters: bool, char or an integer type of at most 32 bits, an enum of at most 32 bits "
		"in the module's namespace or a shared one (qos/modules/sockets.h), void *, std::string_view, std::span<char>, std::span<const char>, "
		"std::span<std::byte> or std::span<const std::byte>");
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static T read(const Word *words) { return static_cast<T>(words[0]); }
};

// An enum (a handle such as netsockets::Socket, a closed set): one word
template <typename T>
	requires std::is_enum_v<T>
struct Parameter<T> {
	static_assert(sizeof(T) <= 4, "export parameters: an enum of at most 32 bits");
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static T read(const Word *words) { return static_cast<T>(words[0]); }
};

// A pointer the export only hands on (a thread's argument), never follows:
// one word, as a number is; the kernel checks nothing about it
template <>
struct Parameter<void *> {
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static void *read(const Word *words) { return reinterpret_cast<void *>(words[0]); }
};

// In the System V convention a std::string_view by value is two stack
// words: its size, then its pointer (libstdc++'s member order)
template <>
struct Parameter<std::string_view> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::TEXT_SIZE, Arg::TEXT};
	static std::string_view read(const Word *words)
	{
		return {reinterpret_cast<const char *>(words[1]), words[0]};
	}
};

// A buffer the export writes into: two stack words, pointer then size
// (libstdc++'s member order). The kernel checks that the caller may write
// all of it.
template <typename Element>
	requires std::is_same_v<Element, char> || std::is_same_v<Element, std::byte>
struct Parameter<std::span<Element>> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::OUT_BUFFER, Arg::OUT_SIZE};
	static std::span<Element> read(const Word *words)
	{
		return {reinterpret_cast<Element *>(words[0]), words[1]};
	}
};

// A buffer the export only reads (e.g. data to write to disk): two stack
// words, pointer then size; the kernel checks that the caller may read
// all of it.
template <typename Element>
	requires std::is_same_v<Element, char> || std::is_same_v<Element, std::byte>
struct Parameter<std::span<const Element>> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::IN_BUFFER, Arg::IN_SIZE};
	static std::span<const Element> read(const Word *words)
	{
		return {reinterpret_cast<const Element *>(words[0]), words[1]};
	}
};

template <typename Result>
consteval bool valid_result()
{
	if constexpr (std::is_void_v<Result>) {
		return true;
	} else {
		return (std::is_integral_v<Result> || std::is_enum_v<Result>) && sizeof(Result) <= sizeof(Word);
	}
}

template <auto F, typename Pointer = decltype(F)>
struct Function;

template <auto F, typename Result, typename... Parameters>
struct Function<F, Result (*)(Parameters...)> {
	static_assert(valid_result<Result>(), "export results: void, or an integer or enum of at most a Word");

	static_assert((!std::is_reference_v<Parameters> && ...), "export parameters are passed by value");

	static constexpr std::uint32_t WORDS = (0 + ... + Parameter<std::remove_cvref_t<Parameters>>::WORDS);
	static_assert(WORDS <= MAX_WORDS, "export takes too many argument words");

	// The parameter part of the function's Itanium-mangled name, exactly
	// as g++ writes it: "jj", "v" for none, "NS_6SocketESt4spanIKSt4byteLj4294967295EE"
	struct Mangled {
		char text[MAX_PARAMETERS];
		std::uint32_t length;
	};
	static consteval Mangled mangle()
	{
		Mangled result{};
		CandidateKey candidates[24] = {CandidateKey{}};
		std::uint32_t candidate_count = 1;
		const auto append = [&](const std::string_view code) {
			for (const char c : code) {
				result.text[result.length++] = c;
			}
		};
		// Where a candidate is; candidate_count if it isn't one (yet)
		const auto find = [&](const CandidateKey candidate) {
			std::uint32_t i = 0;
			while (i < candidate_count && candidates[i] != candidate) {
				++i;
			}
			return i;
		};
		const auto add = [&](const CandidateKey candidate) { candidates[candidate_count++] = candidate; };
		// S_ for candidate 0, then S0_, S1_, ... (base 36)
		const auto substitution = [&](const std::uint32_t at) {
			append("S");
			if (at > 0) {
				constexpr std::string_view DIGITS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
				std::uint32_t value = at - 1, power = 1;
				while (value / power >= 36) {
					power *= 36;
				}
				for (; power > 0; power /= 36) {
					append(DIGITS.substr(value / power % 36, 1));
				}
			}
			append("_");
		};
		// A substitution if candidate exists; otherwise write it out and
		// make it a candidate
		const auto name = [&](const CandidateKey candidate, const auto write) {
			if (const auto at = find(candidate); at < candidate_count) {
				substitution(at);
			} else {
				write();
				add(candidate);
			}
		};
		// A source name: its length, then it ("6Socket")
		const auto source_name = [&](const std::string_view text) {
			char digits[4] = {};
			std::uint32_t count = 0;
			for (auto value = text.size(); value > 0; value /= 10) {
				digits[count++] = static_cast<char>('0' + value % 10);
			}
			while (count > 0) {
				result.text[result.length++] = digits[--count];
			}
			append(text);
		};
		const auto string_view = [&] {
			name({Candidate::STRING_VIEW}, [&] {
				name({Candidate::BASIC_STRING_VIEW}, [&] { append("St17basic_string_view"); });
				append("Ic");
				name({Candidate::CHAR_TRAITS_CHAR}, [&] {
					name({Candidate::CHAR_TRAITS}, [&] { append("St11char_traits"); });
					append("IcE");
				});
				append("E");
			});
		};
		// std::span<[const] char> or std::span<[const] std::byte>
		const auto span = [&](const bool is_byte, const bool constant) {
			const auto kind = is_byte ? (constant ? Candidate::SPAN_CONST_BYTE : Candidate::SPAN_BYTE)
				: (constant ? Candidate::SPAN_CONST_CHAR : Candidate::SPAN_CHAR);
			name({kind}, [&] {
				name({Candidate::SPAN}, [&] { append("St4span"); });
				append("I");
				const auto byte = [&] { name({Candidate::BYTE}, [&] { append("St4byte"); }); };
				if (is_byte && constant) {
					name({Candidate::CONST_BYTE}, [&] {
						append("K");
						byte();
					});
				} else if (is_byte) {
					byte();
				} else if (constant) {
					name({Candidate::CONST_CHAR}, [&] { append("Kc"); });
				} else {
					append("c");
				}
				append(DYNAMIC_EXTENT);
				append("E");
			});
		};
		// An enum of the module: N S_ <its name> E (S_: the module's
		// namespace); one of a namespace several modules share (sockets:
		// qos/modules/sockets.h): N <namespace, or its substitution> <its
		// name> E. Only one level: "sockets::Stream", not "a::b::Stream".
		const auto enumeration = [&](const std::string_view qualified) {
			const auto space = namespace_of(qualified);
			if (space.empty() || space.find("::") != std::string_view::npos) {
				export_enum_must_be_declared_in_the_module_namespace();
			}
			const auto unqualified = qualified.substr(space.size() + 2);
			name({Candidate::ENUMERATION, qualified}, [&] {
				append("N");
				if (space == namespace_of(function_name<F>())) {
					append("S_");
				} else {
					name({Candidate::NAMESPACE, space}, [&] { source_name(space); });
				}
				source_name(unqualified);
				append("E");
			});
		};
		if constexpr (sizeof...(Parameters) == 0) {
			append("v");
		} else {
			(([&] {
				using T = std::remove_cvref_t<Parameters>;
				if constexpr (std::is_same_v<T, std::string_view>) {
					string_view();
				} else if constexpr (std::is_same_v<T, std::span<char>>) {
					span(false, false);
				} else if constexpr (std::is_same_v<T, std::span<const char>>) {
					span(false, true);
				} else if constexpr (std::is_same_v<T, std::span<std::byte>>) {
					span(true, false);
				} else if constexpr (std::is_same_v<T, std::span<const std::byte>>) {
					span(true, true);
				} else if constexpr (std::is_same_v<T, void *>) {
					name({Candidate::VOID_POINTER}, [&] { append("Pv"); });
				} else if constexpr (std::is_enum_v<T>) {
					enumeration(type_name<T>());
				} else {
					append(builtin_code<T>());
				}
			})(), ...);
		}
		return result;
	}
	static constexpr Mangled MANGLED = mangle();

	static consteval Signature signature()
	{
		Signature result{};
		std::uint32_t at = 0;
		((([&] {
			for (const Arg kind : Parameter<std::remove_cvref_t<Parameters>>::KINDS) {
				result.kinds[at++] = kind;
			}
		})()), ...);
		result.count = static_cast<std::uint8_t>(at);
		return result;
	}

	// Word offset of each parameter
	static consteval auto offsets()
	{
		struct {
			std::uint32_t at[sizeof...(Parameters) + 1];
		} result{};
		[[maybe_unused]] std::uint32_t at = 0, i = 0;	// unused without parameters
		((result.at[i++] = at, at += Parameter<std::remove_cvref_t<Parameters>>::WORDS), ...);
		return result;
	}

	template <std::size_t... I>
	static Word call(const Word *words, std::index_sequence<I...>)
	{
		constexpr auto at = offsets();
		if constexpr (std::is_void_v<Result>) {
			F(Parameter<std::remove_cvref_t<Parameters>>::read(words + at.at[I])...);
			return 0;
		} else {
			return static_cast<Word>(F(Parameter<std::remove_cvref_t<Parameters>>::read(words + at.at[I])...));
		}
	}

	static const void *address() { return reinterpret_cast<const void *>(F); }

	static Word invoke(const Word *words)
	{
		return call(words, std::index_sequence_for<Parameters...>{});
	}
};

} // namespace detail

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
