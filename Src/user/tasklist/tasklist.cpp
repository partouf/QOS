// tasklist [SECONDS]: the programs QKernel runs, redrawn every SECONDS
// (default 2) for good, a new page each time (form feed): the uptime and
// temperature, each processor (shared by programs or not,
// Docs/Cooperative.md) with the programs on it, and the programs that
// ended, with their exit codes. Exits with 2 for bad arguments.
#include "qos/modules/cpus.h"
#include "qos/modules/programs.h"
#include "qos/modules/thermal.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <fmt/format.h>

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <time.h>
#include <vector>

namespace tasklist::detail {

constexpr std::uint32_t DEFAULT_SECONDS = 2;

struct Uptime {
	std::uint64_t hours, minutes, seconds;
};

Uptime uptime()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	const auto seconds = static_cast<std::uint64_t>(now.tv_sec);
	return Uptime{seconds / 3600, seconds / 60 % 60, seconds % 60};
}

std::vector<programs::Info> known_programs()
{
	std::vector<programs::Info> found;
	for (std::uint32_t index = 0; index < programs::INFO_PLACES; ++index) {
		programs::Info info{};
		if (programs::info(index, info)) {
			found.push_back(info);
		}
	}
	return found;
}

// One page: everything as it is now
std::string page(const std::uint32_t seconds)
{
	std::string text = "\f";
	const auto up = uptime();
	text += fmt::format("tasklist: up {}:{:02}:{:02}", up.hours, up.minutes, up.seconds);
	if (thermal::count() != 0 && thermal::millicelsius(0) != thermal::NO_TEMPERATURE) {
		text += fmt::format(", {:.1f} C", thermal::millicelsius(0) / 1000.0);
	}
	text += fmt::format(", every {} s\n\n", seconds);
	const auto all = known_programs();
	const auto processors = cpus::count();
	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		std::vector<const programs::Info *> here;
		for (const auto &info : all) {
			if (info.state == programs::INFO_RUNNING && info.cpu == cpu) {
				here.push_back(&info);
			}
		}
		using namespace std::literals;
		const auto kind = cpu == 0 ? "the kernel"sv : cpus::is_shared(cpu) ? "shared"sv : "own core"sv;
		text += fmt::format("CPU {}  {:<10} {} program{}\n", cpu, kind, here.size(), here.size() == 1 ? ""sv : "s"sv);
		for (const auto *info : here) {
			text += fmt::format("    {:>4}  {}\n", info->number, info->name_view());
		}
	}
	bool header = false;
	for (const auto &info : all) {
		if (info.state != programs::INFO_ENDED) {
			continue;
		}
		if (!header) {
			text += "\nended:\n";
			header = true;
		}
		text += fmt::format("    {:>4}  {:<24} CPU {}, exit {:#x}\n", info.number, info.name_view(), info.cpu,
			info.exit_code);
	}
	return text;
}

} // namespace tasklist::detail

int main()
{
	namespace detail = tasklist::detail;
	const auto arguments = qos::runtime::arguments();
	std::uint32_t seconds = detail::DEFAULT_SECONDS;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(),
		arguments[0].data() + arguments[0].size(), seconds).ec != std::errc{}) || seconds == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tasklist [SECONDS]");
		return 2;
	}
	const timespec pause{static_cast<time_t>(seconds), 0};
	for (;;) {
		qos::runtime::print("{}", detail::page(seconds));
		qos::runtime::stream::out().flush();
		nanosleep(&pause, nullptr);
	}
}
