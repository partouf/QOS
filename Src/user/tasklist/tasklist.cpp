// tasklist [SECONDS]: what runs, in the manner of top: redrawn every
// SECONDS (default 2) for good, a new page each time (form feed). The top
// line: uptime, temperature, free memory; then each processor (the
// kernel's, a core of a program's own, or shared, Docs/Cooperative.md)
// with how busy it was over the last interval; then the running programs,
// the busiest first: number, CPU, CPU % over the interval, CPU time, its
// own memory, the shared library pages it uses, its stack, its heap,
// command; then the programs that ended, with their exit codes. Exits with 2
// for bad arguments, 1 without a terminal (its output to a file, as under
// sbin/sshd: it would never end).
#include "qos/modules/channels.h"
#include "qos/modules/cpus.h"
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/modules/thermal.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <fmt/format.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <utility>
#include <string>
#include <string_view>
#include <time.h>
#include <vector>

namespace tasklist::detail {

using namespace std::literals;

constexpr std::uint32_t DEFAULT_SECONDS = 2;
constexpr std::uint32_t BAR_WIDTH = 20;
constexpr std::uint64_t FRAME_BYTES = 4096;
constexpr std::uint64_t MEGABYTE = 1024 * 1024;

std::int64_t monotonic_nanoseconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
}

// What one page saw, to compare the next one with
struct Sample {
	std::int64_t nanoseconds = 0;
	std::uint64_t tsc = 0;
	std::vector<std::uint64_t> halted;		// per processor
	std::vector<std::pair<std::uint32_t, std::uint64_t>> cycles;	// program number, its cycles
};

struct Row {
	programs::Info info;
	double percent;		// < 0: not known yet
};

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

std::string bar(const double fraction)
{
	const auto filled = static_cast<std::uint32_t>(std::clamp(fraction, 0.0, 1.0) * BAR_WIDTH + 0.5);
	return "[" + std::string(filled, '#') + std::string(BAR_WIDTH - filled, '.') + "]";
}

// Its path and arguments
std::string command_of(const programs::Info &info)
{
	programs::Origin origin{};
	return std::string{programs::origin(info.number, origin) ? origin.command_view() : info.name_view()}
		+ (origin.is_copy != 0 ? " (fork)" : "");
}

// One page, and what it saw into now (previous: the page before, or empty)
std::string page(const std::uint32_t seconds, const Sample &previous, Sample &now)
{
	const auto processors = cpus::count();
	now.nanoseconds = monotonic_nanoseconds();
	now.halted.assign(processors, 0);
	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		cpus::Usage usage{};
		if (cpus::usage(cpu, usage)) {
			now.halted[cpu] = usage.halted_cycles;
			now.tsc = usage.tsc;
		}
	}
	const auto all = known_programs();
	for (const auto &info : all) {
		now.cycles.emplace_back(info.number, info.cycles);
	}
	const bool has_previous = previous.tsc != 0 && now.tsc > previous.tsc;
	const double interval = has_previous ? static_cast<double>(now.tsc - previous.tsc) : 0;
	const double cycles_per_second = has_previous && now.nanoseconds > previous.nanoseconds
		? interval / ((now.nanoseconds - previous.nanoseconds) / 1e9) : 0;

	std::string text = "\f";
	const auto up = now.nanoseconds / 1000000000;
	text += fmt::format("tasklist  up {}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60);
	if (thermal::count() != 0 && thermal::millicelsius(0) != thermal::NO_TEMPERATURE) {
		text += fmt::format("  {:.1f} C", thermal::millicelsius(0) / 1000.0);
	}
	text += fmt::format("  memory {} of {} MB free  every {} s\n\n",
		memory::free_frames() * FRAME_BYTES / MEGABYTE, memory::usable_frames() * FRAME_BYTES / MEGABYTE, seconds);

	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		std::uint32_t running = 0;
		for (const auto &info : all) {
			running += info.state == programs::INFO_RUNNING && info.cpu == cpu ? 1 : 0;
		}
		const auto kind = cpu == 0 ? "kernel"sv : cpus::is_shared(cpu) ? "shared"sv : "own core"sv;
		if (has_previous && cpu < previous.halted.size()) {
			const double busy = 1.0 - static_cast<double>(now.halted[cpu] - previous.halted[cpu]) / interval;
			text += fmt::format("CPU {}  {:<9}{:6.1f}%  {}  {} program{}\n", cpu, kind, std::clamp(busy, 0.0, 1.0) * 100,
				bar(busy), running, running == 1 ? ""sv : "s"sv);
		} else {
			text += fmt::format("CPU {}  {:<9}     -   {}  {} program{}\n", cpu, kind, bar(0), running,
				running == 1 ? ""sv : "s"sv);
		}
	}

	std::vector<Row> rows;
	for (const auto &info : all) {
		if (info.state != programs::INFO_RUNNING) {
			continue;
		}
		const auto before = std::find_if(previous.cycles.begin(), previous.cycles.end(),
			[&info](const auto &seen) { return seen.first == info.number; });
		const double percent = has_previous && before != previous.cycles.end() && info.cycles >= before->second
			? static_cast<double>(info.cycles - before->second) / interval * 100 : -1;
		rows.push_back(Row{info, percent});
	}
	std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
		return a.percent != b.percent ? a.percent > b.percent : a.info.number < b.info.number;
	});
	text += fmt::format("\n{:>4} {:>3} {:>6} {:>9} {:>7} {:>6} {:>7} {:>6}  {}\n", "NUM"sv, "CPU"sv, "CPU%"sv, "TIME"sv,
		"MEM"sv, "SHR"sv, "STACK"sv, "HEAP"sv, "COMMAND"sv);
	for (const auto &row : rows) {
		const auto percent = row.percent < 0 ? "-"s : fmt::format("{:.1f}", row.percent);
		text += fmt::format("{:>4} {:>3} {:>6} {:>9} {:>7} {:>6} {:>7} {:>6}  {}\n", row.info.number, row.info.cpu,
			percent, time_text(row.info.cycles, cycles_per_second), size_text(row.info.memory_bytes),
			size_text(row.info.shared_bytes), size_text(row.info.stack_bytes), size_text(row.info.heap_bytes),
			command_of(row.info));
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
		text += fmt::format("{:>4} {:>3}  exit {:#x}  {}  {}\n", info.number, info.cpu, info.exit_code,
			time_text(info.cycles, cycles_per_second), command_of(info));
	}
	return text;
}

} // namespace tasklist::detail

int main()
{
	namespace detail = tasklist::detail;
	// redrawn for good: without a terminal (output to a file, as under
	// sbin/sshd) it would never end and nobody would see it
	if (channels::terminal_of(channels::OUT) == channels::NOT_A_TERMINAL) {
		qos::runtime::println(qos::runtime::stream::err(), "tasklist: needs a terminal (its output goes to a file)");
		return 1;
	}
	const auto arguments = qos::runtime::arguments();
	std::uint32_t seconds = detail::DEFAULT_SECONDS;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(),
		arguments[0].data() + arguments[0].size(), seconds).ec != std::errc{}) || seconds == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tasklist [SECONDS]");
		return 2;
	}
	const timespec pause{static_cast<time_t>(seconds), 0};
	detail::Sample previous;
	for (;;) {
		detail::Sample now;
		qos::runtime::print("{}", detail::page(seconds, previous, now));
		qos::runtime::stream::out().flush();
		previous = std::move(now);
		nanosleep(&pause, nullptr);
	}
}
