// Devices' interrupts for modules (see qos/kernel/device_interrupts.h)
#include "qos/kernel/device_interrupts.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/tick_functions.h"
#include "qos/spinlock.h"

#include <cstdint>

namespace qos::device_interrupts::detail {

struct Entry {
	Handler handler;	// nullptr: free (written last when attached, first when detached)
	std::uintptr_t argument;
};

constinit Entry entries[COUNT] = {};
constinit SpinLock lock;	// attach, detach

constexpr std::uint64_t MSI_ADDRESS = 0xFEE00000;	// the local APICs' window; the destination's APIC ID in bits 12-19
constexpr std::uint32_t MSI_DESTINATION_SHIFT = 12;

} // namespace qos::device_interrupts::detail

namespace qos::device_interrupts {

QOS_CALL std::uint8_t attach(const Handler handler, const std::uintptr_t argument)
{
	const SpinLock::Hold hold{detail::lock};
	for (std::uint32_t i = 0; i < COUNT; ++i) {
		auto &entry = detail::entries[i];
		if (__atomic_load_n(&entry.handler, __ATOMIC_ACQUIRE) == nullptr) {
			entry.argument = argument;
			__atomic_store_n(&entry.handler, handler, __ATOMIC_RELEASE);
			return static_cast<std::uint8_t>(FIRST_VECTOR + i);
		}
	}
	return 0;
}

QOS_CALL bool detach(const std::uint8_t vector)
{
	if (!is_device_vector(vector)) {
		return false;
	}
	const SpinLock::Hold hold{detail::lock};
	auto &entry = detail::entries[vector - FIRST_VECTOR];
	return __atomic_exchange_n(&entry.handler, nullptr, __ATOMIC_ACQ_REL) != nullptr;
}

QOS_CALL Message message_for(const std::uint8_t vector)
{
	// fixed delivery, edge, physical destination: the boot processor
	return {detail::MSI_ADDRESS | std::uint64_t{cpu::get(0).apic_id} << detail::MSI_DESTINATION_SHIFT, vector};
}

QOS_CALL void handle(const std::uint8_t vector)
{
	const auto &entry = detail::entries[vector - FIRST_VECTOR];
	if (const auto handler = __atomic_load_n(&entry.handler, __ATOMIC_ACQUIRE)) {
		handler(entry.argument);
	}
	apic::eoi();
	tick_functions::ask_for_background();
}

} // namespace qos::device_interrupts
