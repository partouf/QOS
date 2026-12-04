// QKernel's module programs: program numbers and the end of a program, for
// modules (interface qos/modules/programs.h). compile.sh makes its import
// library Output/libprograms.so from QKernel's objects.
#include "qos/kernel/programs.h"
#include "qos/kernel/events.h"
#include "qos/abi/module_api.h"
#include "qos/modules/programs.h"
#include "qos/kernel/program.h"
#include "qos/kernel/symbols.h"

#include <cstdint>

std::uint32_t programs::current()
{
	const auto *program = qos::program::current();
	return program != nullptr ? program->number : NONE;
}

namespace programs::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<programs::current>("current", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("programs"), 0,
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

std::uint32_t topic = qos::events::NONE;

} // namespace programs::detail

namespace qos::programs {

QOS_CALL bool register_exports()
{
	::programs::detail::topic = qos::events::create_topic(::programs::TOPIC, qos::events::RING0, qos::events::MODULES_ONLY);
	return ::programs::detail::topic != qos::events::NONE
		&& qos::symbols::register_module(::programs::detail::INFO);
}

QOS_CALL void announce_end(const std::uint32_t id)
{
	qos::events::publish(qos::events::RING0, ::events::Event{::programs::detail::topic, id, ::programs::ENDED, 0, 0});
}

} // namespace qos::programs
