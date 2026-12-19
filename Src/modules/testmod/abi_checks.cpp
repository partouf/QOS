// Compile-time checks of qos/abi/module_api.h's mangling: for each kind of
// parameter, and the ways they share substitutions, the parameter part
// export_function computes against what g++ writes for the same
// declaration (taken from nm, in both widths). Nothing here is exported or called: the
// functions are only declared, in the module's namespace as exports are.
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace testmod {

enum class CheckHandle : std::uint32_t { NONE = 0 };
enum class CheckOther : std::uint32_t { A };

void check_values(std::uint32_t, int, bool, char);
void check_spans(std::uint32_t, std::span<char>, std::span<const char>, std::string_view);
void check_bytes(std::span<std::byte>, std::span<const std::byte>);
void check_char_then_bytes(std::span<char>, std::span<std::byte>);
void check_enum_twice(CheckHandle, CheckHandle);
void check_mixed(std::string_view, CheckHandle, std::span<const std::byte>, CheckOther, CheckHandle);
void check_shared_parts(CheckHandle, std::span<const std::byte>, std::span<std::byte>, CheckHandle, std::uint32_t);
void check_const_bytes_twice(std::span<const std::byte>, std::span<const std::byte>);
void check_pointers(void *, std::uint32_t, void *);
void check_pointer_span(void *, std::span<char>);

} // namespace testmod

namespace testmod::abi_checks::detail {

template <auto F>
consteval std::string_view mangled()
{
	return {qos::module_api::detail::Function<F>::MANGLED.text, qos::module_api::detail::Function<F>::MANGLED.length};
}

// A span's dynamic extent as g++ writes it (std::size_t's code and
// (std::size_t) -1): the only part that differs in 64-bit code (the
// 64-bit image, Docs/LongMode.md), where g++ writes the same names otherwise
#if defined(__x86_64__)
#define EXTENT "Lm18446744073709551615E"
#else
#define EXTENT "Lj4294967295E"
#endif

static_assert(mangled<testmod::check_values>() == "jibc");
static_assert(mangled<testmod::check_pointers>() == "PvjS0_");
static_assert(mangled<testmod::check_pointer_span>() == "PvSt4spanIc" EXTENT "E");
static_assert(mangled<testmod::check_spans>()
	== "jSt4spanIc" EXTENT "ES0_IKc" EXTENT "ESt17basic_string_viewIcSt11char_traitsIcEE");
static_assert(mangled<testmod::check_bytes>() == "St4spanISt4byte" EXTENT "ES0_IKS1_" EXTENT "E");
static_assert(mangled<testmod::check_char_then_bytes>() == "St4spanIc" EXTENT "ES0_ISt4byte" EXTENT "E");
static_assert(mangled<testmod::check_enum_twice>() == "NS_11CheckHandleES0_");
static_assert(mangled<testmod::check_mixed>()
	== "St17basic_string_viewIcSt11char_traitsIcEENS_11CheckHandleESt4spanIKSt4byte" EXTENT "ENS_10CheckOtherES4_");
static_assert(mangled<testmod::check_shared_parts>()
	== "NS_11CheckHandleESt4spanIKSt4byte" EXTENT "ES1_IS2_" EXTENT "ES0_j");
static_assert(mangled<testmod::check_const_bytes_twice>() == "St4spanIKSt4byte" EXTENT "ES3_");

#undef EXTENT

} // namespace testmod::abi_checks::detail
