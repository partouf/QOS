// QKernel's module cpus: the processors for modules (interface
// qos/modules/cpus.h, QKernel's side qos/kernel/cpu.h). compile.sh makes
// its import library Output/libcpus.so from QKernel's objects.
#include "qos/kernel/cpu.h"
#include "qos/kernel/forwarded_calls.h"
#include "qos/kernel/symbols.h"
#include "qos/abi/module_api.h"
#include "qos/modules/cpus.h"
#include "qos/modules/programs.h"
#include "qos/memory.h"

#include <cstdint>

namespace cpus::detail {

// The kernel's enums and the interface's go value for value
static_assert(static_cast<int>(qos::topology::CoreType::OTHER) == static_cast<int>(cpus::CoreType::OTHER)
	&& static_cast<int>(qos::topology::CoreType::EFFICIENCY) == static_cast<int>(cpus::CoreType::EFFICIENCY));
static_assert(static_cast<int>(qos::topology::Source::AMD_LEGACY) == static_cast<int>(cpus::TopologySource::AMD_LEGACY)
	&& static_cast<int>(qos::topology::Source::LEAF_0B) == static_cast<int>(cpus::TopologySource::LEAF_0B));

// A module's function and its argument, for cpu::run_on_all; on the
// caller's stack, which every processor can reach (the kernel area)
struct ModuleCall {
	void (*function)(std::uintptr_t argument);
	std::uintptr_t argument;
};

QOS_CALL void call_module_function(void *packed)
{
	const auto *call = static_cast<const ModuleCall *>(packed);
	call->function(call->argument);
}

// The boot processor's part of share() and unshare(): it adds the tasks
QOS_CALL std::uint32_t share_there(void *cpu)
{
	return qos::cpu::share(*static_cast<const std::uint32_t *>(cpu)) ? 1 : 0;
}

QOS_CALL std::uint32_t unshare_there(void *cpu)
{
	return qos::cpu::unshare(*static_cast<const std::uint32_t *>(cpu)) ? 1 : 0;
}

} // namespace cpus::detail

std::uint32_t cpus::count()
{
	std::uint32_t running = 0;
	for (std::uint32_t i = 0; i < qos::cpu::count(); ++i) {
		running += qos::cpu::get(i).state == qos::cpu::State::RUNNING ? 1 : 0;
	}
	return running;
}

std::uint32_t cpus::current()
{
	const auto *self = qos::cpu::current();
	return self != nullptr ? self->number : 0;	// before qos::smp only the boot processor runs
}

std::uint32_t cpus::run_on_all(const std::uintptr_t function, const std::uintptr_t argument)
{
	detail::ModuleCall call{reinterpret_cast<void (*)(std::uintptr_t)>(function), argument};
	return qos::cpu::run_on_all(detail::call_module_function, &call);
}

bool cpus::usage(const std::uint32_t cpu, const std::span<char> out)
{
	if (out.size() != sizeof(Usage) || cpu >= qos::cpu::count()) {
		return false;
	}
	const auto halted = qos::cpu::halted_cycles_now(cpu);
	const Usage usage{halted, qos::cpu::read_tsc()};
	memcpy(out.data(), &usage, sizeof(usage));
	return true;
}

bool cpus::topology(const std::uint32_t cpu, const std::span<char> out)
{
	if (out.size() != sizeof(Topology) || cpu >= qos::cpu::count()) {
		return false;
	}
	const auto &place = qos::cpu::get(cpu).place;
	const Topology topology{place.apic_id, place.package_id(), place.core_id(), place.thread(), place.l2_id(),
		place.l3_id(), static_cast<CoreType>(place.core_type), static_cast<TopologySource>(place.source),
		place.l2_shift != qos::topology::UNKNOWN_SHIFT, place.l3_shift != qos::topology::UNKNOWN_SHIFT};
	memcpy(out.data(), &topology, sizeof(topology));
	return true;
}

bool cpus::is_shared(const std::uint32_t cpu)
{
	return qos::cpu::is_shared(cpu);
}

bool cpus::share(const std::uint32_t cpu)
{
	auto copy = cpu;
	return qos::forwarded_calls::call(detail::share_there, &copy) != 0;
}

bool cpus::unshare(const std::uint32_t cpu)
{
	auto copy = cpu;
	return qos::forwarded_calls::call(detail::unshare_there, &copy) != 0;
}

bool cpus::is_leaving(const std::uint32_t cpu)
{
	return qos::cpu::is_leaving(cpu);
}

namespace cpus::detail {

constexpr std::uint32_t PRIVILEGED = qos::module_api::up_to_clearance(programs::CLEARANCE_PRIVILEGED_USERS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<cpus::count>("count"),
	qos::module_api::export_function<cpus::is_shared>("is_shared"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(cpus::usage)>("usage"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(cpus::topology)>("topology"),
	qos::module_api::export_function<cpus::run_on_all>("run_on_all", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<cpus::share>("share", detail::PRIVILEGED),
	qos::module_api::export_function<cpus::unshare>("unshare", detail::PRIVILEGED),
	qos::module_api::export_function<cpus::is_leaving>("is_leaving"),
	qos::module_api::export_function<cpus::current>("current"),
};

constexpr qos::module_api::ModuleInfo INFO{
	qos::module_api::MAGIC, qos::module_api::VERSION, qos::module_api::module_name("cpus"),
	EXPORTS, sizeof(EXPORTS) / sizeof(EXPORTS[0]), nullptr};

} // namespace cpus::detail

namespace qos::cpu {

QOS_CALL bool register_exports()
{
	return qos::symbols::register_module(::cpus::detail::INFO);
}

} // namespace qos::cpu
