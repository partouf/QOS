// The module perf: the performance counters switched on on every core
// (interface qos/modules/perf.h, Docs/Perf.md; counters.cpp). This file
// holds the exports.
#include "claims.h"
#include "counters.h"

#include "qos/memory.h"
#include "qos/modules/perf.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <span>
#include <vector>

namespace perf::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	counters::start();
	claims::start();
	return 0;	// also without counters: info() says NONE
}

} // namespace perf::detail

bool perf::info(const std::span<char> out)
{
	if (out.size() != sizeof(Info)) {
		return false;
	}
	memcpy(out.data(), &counters::found(), sizeof(Info));
	return true;
}

std::uint32_t perf::claim(const std::uint64_t selection)
{
	return claims::claim(selection);
}

bool perf::release(const std::uint32_t cpu, const std::uint32_t counter)
{
	return claims::release(cpu, counter);
}

std::uint32_t perf::claim_all(const std::uint64_t selection)
{
	return claims::claim_all(selection);
}

bool perf::read_all(const std::span<const char> selections, const std::span<char> out)
{
	constexpr auto VALUE = sizeof(std::uint64_t);
	if (selections.size() % VALUE != 0 || out.size() % VALUE != 0) {
		return false;
	}
	std::vector<std::uint64_t> wanted(selections.size() / VALUE);
	memcpy(wanted.data(), selections.data(), selections.size());
	std::vector<std::uint64_t> values(out.size() / VALUE);
	if (!claims::read_all(wanted, values)) {
		return false;
	}
	memcpy(out.data(), values.data(), out.size());
	return true;
}

std::uint32_t perf::release_all(const std::uint64_t selection)
{
	return claims::release_all(selection);
}

namespace perf::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(perf::info)>("info"),
	qos::module_api::export_function<perf::claim>("claim"),
	qos::module_api::export_function<perf::release>("release"),
	qos::module_api::export_function<perf::claim_all>("claim_all"),
	qos::module_api::export_function<static_cast<bool (*)(std::span<const char>, std::span<char>)>(perf::read_all)>("read_all"),
	qos::module_api::export_function<perf::release_all>("release_all"),
};

} // namespace perf::detail

QOS_MODULE("perf", perf::detail::EXPORTS, perf::detail::init);
