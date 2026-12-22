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

namespace perf::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::span<char>)>(perf::info)>("info"),
	qos::module_api::export_function<perf::claim>("claim"),
	qos::module_api::export_function<perf::release>("release"),
};

} // namespace perf::detail

QOS_MODULE("perf", perf::detail::EXPORTS, perf::detail::init);
