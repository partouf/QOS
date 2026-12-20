// QKernel's module randomness: random bytes for modules and programs
// (interface qos/modules/randomness.h, QKernel's side
// qos/kernel/randomness.h). compile.sh makes its import library
// Output/librandomness.so from QKernel's objects.
#include "qos/kernel/randomness.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/modules/randomness.h"

#include <span>

bool randomness::fill(const std::span<char> out)
{
	return qos::randomness::fill(out);
}

namespace randomness::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<randomness::fill>("fill"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("randomness"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace randomness::detail

namespace qos::randomness {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::randomness::detail::INFO);
}

} // namespace qos::randomness
