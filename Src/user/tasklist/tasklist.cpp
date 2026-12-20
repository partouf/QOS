// tasklist [-a] [-l]: the programs, once, in the manner of ps (bin/ftasklist
// is the one that keeps redrawing, as top). One line per running program, in
// number order: number, the program that started it, its CPU, its state, its
// CPU time, its own memory, command. -a also lists the programs that ended
// (state X) with their exit codes; -l adds the shared library pages it uses,
// its stack and its heap. Exits with 2 for bad arguments.
#include "qos/modules/cpus.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <fmt/format.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <time.h>
#include <vector>

namespace tasklist::detail {

using namespace std::literals;

constexpr std::uint64_t MEGABYTE = 1024 * 1024;
constexpr long TSC_MEASURE_NANOSECONDS = 20000000;

struct Options {
	bool show_ended = false;
	bool is_long = false;
};

std::int64_t monotonic_nanoseconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
}

std::uint64_t tsc_now()
{
	cpus::Usage usage{};
	return cpus::usage(0, usage) ? usage.tsc : 0;
}

// TSC cycles per second, measured over a short wait; 0 if not known
double cycles_per_second()
{
	const auto tsc_before = tsc_now();
	const auto nanoseconds_before = monotonic_nanoseconds();
	const timespec pause{0, TSC_MEASURE_NANOSECONDS};
	nanosleep(&pause, nullptr);
	const auto tsc_after = tsc_now();
	const auto nanoseconds_after = monotonic_nanoseconds();
	if (tsc_before == 0 || tsc_after <= tsc_before || nanoseconds_after <= nanoseconds_before) {
		return 0;
	}
	return static_cast<double>(tsc_after - tsc_before) / ((nanoseconds_after - nanoseconds_before) / 1e9);
}

std::vector<programs::Info> known_programs()
{
	std::vector<programs::Info> found;
	const auto places = programs::places();
	for (std::uint32_t index = 0; index < places; ++index) {
		programs::Info info{};
		if (programs::info(index, info)) {
			found.push_back(info);
		}
	}
	std::sort(found.begin(), found.end(),
		[](const programs::Info &a, const programs::Info &b) { return a.number < b.number; });
	return found;
}

std::string time_text(const std::uint64_t cycles, const double cycles_per_second)
{
	if (cycles_per_second <= 0) {
		return "-";
	}
	const auto hundredths = static_cast<std::uint64_t>(cycles / cycles_per_second * 100);
	return fmt::format("{}:{:02}.{:02}", hundredths / 6000, hundredths / 100 % 60, hundredths % 100);
}

std::string size_text(const std::uint32_t bytes)
{
	return bytes >= 10 * MEGABYTE ? fmt::format("{}M", bytes / MEGABYTE) : fmt::format("{}K", bytes / 1024);
}

std::string parent_text(const programs::Origin &origin, const bool has_origin)
{
	return has_origin && origin.parent != programs::NONE ? fmt::format("{}", origin.parent) : "-"s;
}

// Its path and arguments
std::string command_text(const programs::Info &info, const programs::Origin &origin, const bool has_origin)
{
	return std::string{has_origin ? origin.command_view() : info.name_view()}
		+ (has_origin && origin.is_copy != 0 ? " (fork)" : "");
}

bool parse(const std::vector<std::string_view> &arguments, Options &options)
{
	for (const auto argument : arguments) {
		if (argument.size() < 2 || argument[0] != '-') {
			return false;
		}
		for (const char letter : argument.substr(1)) {
			if (letter == 'a') {
				options.show_ended = true;
			} else if (letter == 'l') {
				options.is_long = true;
			} else {
				return false;
			}
		}
	}
	return true;
}

std::string listing(const Options &options)
{
	const auto per_second = cycles_per_second();
	std::string text = fmt::format("{:>4} {:>4} {:>3} {:>4} {:>9} {:>6}", "NUM"sv, "PAR"sv, "CPU"sv, "STAT"sv,
		"TIME"sv, "MEM"sv);
	if (options.is_long) {
		text += fmt::format(" {:>6} {:>6} {:>6}", "SHR"sv, "STACK"sv, "HEAP"sv);
	}
	if (options.show_ended) {
		text += fmt::format(" {:>10}", "EXIT"sv);
	}
	text += "  COMMAND\n";

	for (const auto &info : known_programs()) {
		const bool is_running = info.state == programs::INFO_RUNNING;
		if (!is_running && !options.show_ended) {
			continue;
		}
		programs::Origin origin{};
		const bool has_origin = programs::origin(info.number, origin);
		text += fmt::format("{:>4} {:>4} {:>3} {:>4} {:>9} {:>6}", info.number, parent_text(origin, has_origin), info.cpu,
			is_running ? "R"sv : "X"sv, time_text(info.cycles, per_second), size_text(info.memory_bytes));
		if (options.is_long) {
			text += fmt::format(" {:>6} {:>6} {:>6}", size_text(info.shared_bytes), size_text(info.stack_bytes),
				size_text(info.heap_bytes));
		}
		if (options.show_ended) {
			text += is_running ? fmt::format(" {:>10}", "-"sv) : fmt::format(" {:>#10x}", info.exit_code);
		}
		text += "  " + command_text(info, origin, has_origin) + "\n";
	}
	return text;
}

} // namespace tasklist::detail

int main()
{
	namespace detail = tasklist::detail;
	const auto arguments = qos::runtime::arguments();
	detail::Options options;
	if (!detail::parse({arguments.begin(), arguments.end()}, options)) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tasklist [-a] [-l]");
		return 2;
	}
	qos::runtime::print("{}", detail::listing(options));
	return 0;
}
