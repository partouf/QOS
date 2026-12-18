// Compile-time checks of qos/abi/module_api.h's mangling: for each kind of
// parameter, and the ways they share substitutions, the parameter part
// export_function computes against what g++ writes for the same
// declaration (taken from nm). Nothing here is exported or called: the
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

static_assert(mangled<testmod::check_values>() == "jibc");
static_assert(mangled<testmod::check_pointers>() == "PvjS0_");
static_assert(mangled<testmod::check_pointer_span>() == "PvSt4spanIcLj4294967295EE");
static_assert(mangled<testmod::check_spans>()
	== "jSt4spanIcLj4294967295EES0_IKcLj4294967295EESt17basic_string_viewIcSt11char_traitsIcEE");
static_assert(mangled<testmod::check_bytes>() == "St4spanISt4byteLj4294967295EES0_IKS1_Lj4294967295EE");
static_assert(mangled<testmod::check_char_then_bytes>() == "St4spanIcLj4294967295EES0_ISt4byteLj4294967295EE");
static_assert(mangled<testmod::check_enum_twice>() == "NS_11CheckHandleES0_");
static_assert(mangled<testmod::check_mixed>()
	== "St17basic_string_viewIcSt11char_traitsIcEENS_11CheckHandleESt4spanIKSt4byteLj4294967295EENS_10CheckOtherES4_");
static_assert(mangled<testmod::check_shared_parts>()
	== "NS_11CheckHandleESt4spanIKSt4byteLj4294967295EES1_IS2_Lj4294967295EES0_j");
static_assert(mangled<testmod::check_const_bytes_twice>() == "St4spanIKSt4byteLj4294967295EES3_");

} // namespace testmod::abi_checks::detail
