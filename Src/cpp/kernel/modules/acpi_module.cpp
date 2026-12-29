// QKernel's module acpi: the ACPI tables, read only, and restarting the machine (interface
// qos/modules/acpi.h, kernel side qos/kernel/acpi.h). Open to programs (through
// INT 0x81, with the usual checks of their buffers) and modules.
// compile.sh makes its import library Output/libacpi.so from QKernel's
// objects.
#include "qos/kernel/acpi.h"
#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/acpi.h"
#include "qos/kernel/symbols.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <span>
#include <string_view>

bool acpi::table(const std::uint32_t index, const std::span<char> out)
{
	Table result;
	if (out.size() != sizeof(Table) || !qos::acpi::table(index, result)) {
		return false;
	}
	memcpy(out.data(), &result, sizeof(result));	// the caller's buffer need not be aligned
	return true;
}

std::uint32_t acpi::read(const std::uint32_t index, const std::uint32_t offset, const std::span<char> out)
{
	return qos::acpi::read(index, offset, out.data(), out.size());
}

std::uint32_t acpi::find(const std::string_view signature)
{
	return qos::acpi::find(signature);
}

namespace acpi::detail {

// The reset itself on the boot processor, which does the kernel's work
QOS_CALL std::uint32_t restart_there(void *)
{
	qos::acpi::restart();
}

} // namespace acpi::detail

void acpi::restart()
{
	static_cast<void>(qos::forwarded_calls::call(acpi::detail::restart_there, nullptr));
}

namespace acpi::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(acpi::table)>("table"),
	qos::module_api::export_function<acpi::read>("read"),
	qos::module_api::export_function<acpi::find>("find"),
	qos::module_api::export_function<acpi::restart>("restart",
		qos::module_api::up_to_clearance(::programs::CLEARANCE_PRIVILEGED_USERS)),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("acpi"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace acpi::detail

namespace qos::acpi {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::acpi::detail::INFO);
}

} // namespace qos::acpi
