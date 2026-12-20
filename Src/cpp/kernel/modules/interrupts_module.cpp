// QKernel's module interrupts: devices' interrupts for drivers (interface
// qos/modules/interrupts.h, QKernel's side qos/kernel/device_interrupts.h).
// compile.sh makes its import library Output/libinterrupts.so from
// QKernel's objects.
#include "qos/kernel/device_interrupts.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/memory.h"
#include "qos/modules/interrupts.h"

#include <cstdint>
#include <span>

bool interrupts::attach(const std::uintptr_t function, const std::uintptr_t argument, const std::span<char> message)
{
	if (message.size() != sizeof(Message) || function == 0) {
		return false;
	}
	const auto vector = qos::device_interrupts::attach(reinterpret_cast<qos::device_interrupts::Handler>(function), argument);
	if (vector == 0) {
		return false;
	}
	const auto sent = qos::device_interrupts::message_for(vector);
	const Message result{sent.address, sent.data, vector};
	memcpy(message.data(), &result, sizeof(result));
	return true;
}

bool interrupts::detach(const std::uint32_t vector)
{
	return vector <= 0xFF && qos::device_interrupts::detach(static_cast<std::uint8_t>(vector));
}

namespace interrupts::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uintptr_t, std::uintptr_t, std::span<char>)>(interrupts::attach)>(
		"attach", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<interrupts::detach>("detach", qos::module_api::MODULES_ONLY),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("interrupts"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace interrupts::detail

namespace qos::device_interrupts {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::interrupts::detail::INFO);
}

} // namespace qos::device_interrupts
