// lscpu: the processors and how they sit in the machine (cpus::topology,
// Docs/Threads.md, "What processors share"): per processor its APIC ID, package, core,
// thread within the core, the L2 and L3 it uses, its kind on a hybrid
// processor (P or E) and what it runs (the kernel, programs of their own,
// or shared: Docs/Cooperative.md); then a summary: packages, cores,
// threads per core, how many processors share each cache.
#include "qos/modules/cpus.h"
#include "qos/runtime/print.h"

#include <fmt/format.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lscpu::detail {

using namespace std::literals;

struct Processor {
	std::uint32_t number;
	cpus::Topology topology;
};

std::string cache_text(const std::uint32_t id, const bool is_known)
{
	if (!is_known) {
		return "?";
	}
	return id == cpus::TOPOLOGY_NONE ? "-" : fmt::format("{}", id);
}

std::string_view type_text(const cpus::CoreType type)
{
	switch (type) {
	case cpus::CoreType::ONE_KIND:
		return ""sv;
	case cpus::CoreType::PERFORMANCE:
		return "P"sv;
	case cpus::CoreType::EFFICIENCY:
		return "E"sv;
	case cpus::CoreType::OTHER:
		return "?"sv;
	}
	return "?"sv;
}

std::string_view use_text(const std::uint32_t number)
{
	if (number == 0) {
		return "kernel"sv;
	}
	return cpus::is_shared(number) ? "shared"sv : "programs"sv;
}

std::string_view source_text(const cpus::TopologySource source)
{
	switch (source) {
	case cpus::TopologySource::NONE:
		return "nothing known"sv;
	case cpus::TopologySource::LEAF_1F:
		return "CPUID leaf 0x1F"sv;
	case cpus::TopologySource::LEAF_0B:
		return "CPUID leaf 0x0B"sv;
	case cpus::TopologySource::INTEL_LEGACY:
		return "CPUID leaves 1 and 4"sv;
	case cpus::TopologySource::AMD_LEGACY:
		return "CPUID leaves 0x80000008 and 0x8000001E"sv;
	}
	return "?"sv;
}

// The different values of field among the processors, and how many have each
template <typename Field>
std::vector<std::pair<std::uint32_t, std::uint32_t>> groups(const std::vector<Processor> &processors, Field field)
{
	std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
	for (const auto &processor : processors) {
		const auto value = field(processor.topology);
		auto place = std::ranges::find(found, value, &std::pair<std::uint32_t, std::uint32_t>::first);
		if (place == found.end()) {
			found.emplace_back(value, 1);
		} else {
			++place->second;
		}
	}
	return found;
}

std::string plural(const std::size_t count, const std::string_view word)
{
	return fmt::format("{} {}{}", count, word, count == 1 ? "" : "s");
}

// "3 L2 caches, each shared by 2 processors" (or "of 1, 2 processors" when they differ)
std::string cache_summary(const std::vector<Processor> &processors, const std::string_view name, const bool is_l2)
{
	const auto field = [is_l2](const cpus::Topology &topology) { return is_l2 ? topology.l2 : topology.l3; };
	const bool is_known = std::ranges::all_of(processors,
		[is_l2](const Processor &processor) { return (is_l2 ? processor.topology.l2_known : processor.topology.l3_known) != 0; });
	if (!is_known) {
		return fmt::format("{}: not known", name);
	}
	auto caches = groups(processors, field);
	std::erase_if(caches, [](const auto &group) { return group.first == cpus::TOPOLOGY_NONE; });
	if (caches.empty()) {
		return fmt::format("no {}", name);
	}
	const auto [fewest, most] = std::ranges::minmax(caches, {}, &std::pair<std::uint32_t, std::uint32_t>::second);
	if (caches.size() == 1) {
		return fmt::format("1 {}, shared by {}", name, plural(most.second, "processor"sv));
	}
	if (fewest.second == most.second) {
		return fmt::format("{} {}, each shared by {}", caches.size(), name, plural(most.second, "processor"sv));
	}
	return fmt::format("{} {}, shared by {} to {} processors", caches.size(), name, fewest.second, most.second);
}

} // namespace lscpu::detail

int main()
{
	using namespace std::literals;
	namespace detail = lscpu::detail;
	std::vector<detail::Processor> processors;
	for (std::uint32_t number = 0; number < cpus::count(); ++number) {
		detail::Processor processor{number, {}};
		if (cpus::topology(number, processor.topology)) {
			processors.push_back(processor);
		}
	}
	if (processors.empty()) {
		qos::runtime::println("lscpu: no processor answered");
		return 1;
	}

	qos::runtime::println("cpu  apic  package  core  thread    L2    L3  type  runs");
	for (const auto &[number, topology] : processors) {
		qos::runtime::println("{:3}  0x{:02X}  {:7}  {:4}  {:6}  {:>4}  {:>4}  {:4}  {}", number, topology.apic_id,
			topology.package, topology.core, topology.thread, detail::cache_text(topology.l2, topology.l2_known != 0),
			detail::cache_text(topology.l3, topology.l3_known != 0), detail::type_text(topology.core_type),
			detail::use_text(number));
	}

	const auto packages = detail::groups(processors, [](const cpus::Topology &topology) { return topology.package; });
	const auto cores = detail::groups(processors, [](const cpus::Topology &topology) { return topology.core; });
	const auto most_threads = std::ranges::max(cores, {}, &std::pair<std::uint32_t, std::uint32_t>::second).second;
	qos::runtime::println("{}, {}, {} per core: {} ({})", detail::plural(packages.size(), "package"sv),
		detail::plural(cores.size(), "core"sv), detail::plural(most_threads, "thread"sv),
		detail::plural(processors.size(), "processor"sv), detail::source_text(processors.front().topology.source));
	qos::runtime::println("{}; {}", detail::cache_summary(processors, "L2"sv, true),
		detail::cache_summary(processors, "L3"sv, false));
	const auto performance = std::ranges::count(processors, cpus::CoreType::PERFORMANCE,
		[](const detail::Processor &processor) { return processor.topology.core_type; });
	const auto efficiency = std::ranges::count(processors, cpus::CoreType::EFFICIENCY,
		[](const detail::Processor &processor) { return processor.topology.core_type; });
	if (performance + efficiency > 0) {
		qos::runtime::println("hybrid: {} on P-cores, {} on E-cores", performance, efficiency);
	}
	return 0;
}
