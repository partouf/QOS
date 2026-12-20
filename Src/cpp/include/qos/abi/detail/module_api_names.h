#pragma once

// How qos/abi/module_api.h names types and functions at compile time: the
// Itanium codes of built-in types, a type's or function's qualified name
// from __PRETTY_FUNCTION__, and the candidates for substitutions in a
// mangled name. Only for module_api.h's detail/module_api_function.h.

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace qos::module_api::detail {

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

} // namespace qos::module_api::detail
