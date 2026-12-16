// ftasklist [SECONDS]: tasklist drawn with FTXUI (the port ftxui:
// Docs/Ui.md), redrawn every SECONDS (default 2) for good. FTXUI lays out
// the page (a title bar, a gauge per core, a table of programs with
// borders) into its own grid of cells; the grid goes to the terminal as
// text, FTXUI's box and block characters (Unicode) as their CP437
// equivalents, which VGA text mode shows. Redrawn in place as FTXUI does:
// the terminal cleared once ('\f'), then each page over the last one,
// after Screen::ResetPosition (back to the first row: "\r", cursor up;
// channels' terminals follow it, Src/modules/channels/escape_sequences.h).
// Exits with 2 for bad arguments, 1 without a terminal (its output to a
// file, as under sbin/sshd: it would never end).
#include "qos/modules/channels.h"
#include "qos/modules/cpus.h"
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/modules/thermal.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <ftxui/dom/elements.hpp>
#include <ftxui/dom/node.hpp>
#include <ftxui/dom/table.hpp>
#include <ftxui/screen/screen.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <time.h>
#include <utility>
#include <vector>

namespace ftasklist::detail {

using namespace std::literals;

constexpr std::uint32_t DEFAULT_SECONDS = 2;
// The terminal's size now, without its last row: the cursor's line after
// the page
struct Page {
	int columns;
	int rows;
};
Page page()
{
	channels::Size size{80, 25};
	static_cast<void>(channels::size(channels::OUT, size));	// a file: those
	return {static_cast<int>(size.columns), static_cast<int>(size.rows) - 1};
}
constexpr std::uint64_t MEGABYTE = 1024 * 1024;

// ---- What runs: the same sources as tasklist ----

struct Sample {
	std::uint64_t tsc = 0;
	std::vector<std::uint64_t> halted;
	std::vector<std::pair<std::uint32_t, std::uint64_t>> cycles;	// program number, its cycles
};

std::vector<programs::Info> running_programs()
{
	std::vector<programs::Info> found;
	for (std::uint32_t index = 0; index < programs::INFO_PLACES; ++index) {
		programs::Info info{};
		if (programs::info(index, info) && info.state == programs::INFO_RUNNING) {
			found.push_back(info);
		}
	}
	return found;
}

std::int64_t uptime_seconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}

// ---- The page, in FTXUI's elements ----

ftxui::Element page(const Sample &previous, Sample &now)
{
	const auto processors = cpus::count();
	now.halted.assign(processors, 0);
	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		cpus::Usage usage{};
		if (cpus::usage(cpu, usage)) {
			now.halted[cpu] = usage.halted_cycles;
			now.tsc = usage.tsc;
		}
	}
	const auto all = running_programs();
	for (const auto &info : all) {
		now.cycles.emplace_back(info.number, info.cycles);
	}
	const bool has_previous = previous.tsc != 0 && now.tsc > previous.tsc;
	const double interval = has_previous ? static_cast<double>(now.tsc - previous.tsc) : 1;

	const auto up = uptime_seconds();
	std::string status = fmt::format("up {}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60);
	if (thermal::count() != 0 && thermal::millicelsius(0) != thermal::NO_TEMPERATURE) {
		status += fmt::format("   {:.1f} C", thermal::millicelsius(0) / 1000.0);
	}
	status += fmt::format("   {} of {} MB free", memory::free_frames() * 4096 / MEGABYTE,
		memory::usable_frames() * 4096 / MEGABYTE);

	ftxui::Elements cores;
	// the boot processor: QKernel's, no programs; its idle hlt isn't counted
	// (cpu::halt), so it has no load to show
	cores.push_back(ftxui::text("CPU 0 kernel"));
	for (std::uint32_t cpu = 1; cpu < processors; ++cpu) {
		const double busy = has_previous && cpu < previous.halted.size()
			? std::clamp(1.0 - static_cast<double>(now.halted[cpu] - previous.halted[cpu]) / interval, 0.0, 1.0) : 0.0;
		cores.push_back(ftxui::hbox({
			ftxui::text(fmt::format("CPU {} {:<8} ", cpu, cpus::is_shared(cpu) ? "shared"sv : "own core"sv)),
			ftxui::gauge(static_cast<float>(busy)) | ftxui::flex,
			ftxui::text(fmt::format(" {:5.1f}%", busy * 100)),
		}));
	}

	std::vector<std::vector<std::string>> rows{{"Number", "CPU", "CPU %", "Memory", "Name"}};
	for (const auto &info : all) {
		const auto before = std::find_if(previous.cycles.begin(), previous.cycles.end(),
			[&info](const auto &seen) { return seen.first == info.number; });
		const auto percent = has_previous && before != previous.cycles.end() && info.cycles >= before->second
			? fmt::format("{:.1f}", static_cast<double>(info.cycles - before->second) / interval * 100) : "-"s;
		rows.push_back({fmt::format("{}", info.number), fmt::format("{}", info.cpu), percent,
			fmt::format("{}K", info.memory_bytes / 1024), std::string{info.name_view()}});
	}
	ftxui::Table table{rows};
	table.SelectAll().Border(ftxui::LIGHT);
	table.SelectRow(0).Decorate(ftxui::bold);
	table.SelectRow(0).SeparatorHorizontal(ftxui::LIGHT);
	table.SelectAll().SeparatorVertical(ftxui::LIGHT);

	return ftxui::vbox({
		ftxui::hbox({ftxui::text(" ftasklist ") | ftxui::bold, ftxui::filler(), ftxui::text(status + " ")}),
		ftxui::separator(),
		ftxui::vbox(std::move(cores)),
		ftxui::separator(),
		table.Render(),
	});
}

// ---- Cells to text, until QOS takes cells ----

// FTXUI's characters as CP437 bytes: ASCII as it is, the box and block
// characters it draws with as their CP437 equivalents (rounded corners as
// plain ones), anything else as '?'
char cp437_of(const std::string_view character)
{
	if (character.empty()) {
		return ' ';
	}
	if (character.size() == 1) {
		return static_cast<unsigned char>(character[0]) < 0x80 ? character[0] : '?';
	}
	if (character.size() != 3) {
		return '?';
	}
	const std::uint32_t point = (static_cast<std::uint32_t>(character[0] & 0x0F) << 12)
		| (static_cast<std::uint32_t>(character[1] & 0x3F) << 6) | static_cast<std::uint32_t>(character[2] & 0x3F);
	switch (point) {
	case 0x2500: case 0x2501: case 0x254C: case 0x2504: return '\xC4';	// ─ ━ ╌ ┄
	case 0x2502: case 0x2503: case 0x254E: case 0x2506: return '\xB3';	// │ ┃ ╎ ┆
	case 0x250C: case 0x256D: case 0x250F: return '\xDA';	// ┌ ╭ ┏
	case 0x2510: case 0x256E: case 0x2513: return '\xBF';	// ┐ ╮ ┓
	case 0x2514: case 0x2570: case 0x2517: return '\xC0';	// └ ╰ ┗
	case 0x2518: case 0x256F: case 0x251B: return '\xD9';	// ┘ ╯ ┛
	case 0x251C: case 0x2523: return '\xC3';	// ├
	case 0x2524: case 0x252B: return '\xB4';	// ┤
	case 0x252C: case 0x2533: return '\xC2';	// ┬
	case 0x2534: case 0x253B: return '\xC1';	// ┴
	case 0x253C: case 0x254B: return '\xC5';	// ┼
	case 0x2550: return '\xCD';	// ═
	case 0x2551: return '\xBA';	// ║
	case 0x2554: return '\xC9';	// ╔
	case 0x2557: return '\xBB';	// ╗
	case 0x255A: return '\xC8';	// ╚
	case 0x255D: return '\xBC';	// ╝
	case 0x2588: case 0x2589: case 0x258A: case 0x258B: return '\xDB';	// █ and most of one
	case 0x258C: case 0x258D: return '\xDD';	// ▌ about half
	case 0x258E: case 0x258F: return ' ';	// a sliver: nothing
	case 0x2580: return '\xDF';	// ▀
	case 0x2584: return '\xDC';	// ▄
	case 0x2591: return '\xB0';	// ░
	case 0x2592: return '\xB1';	// ▒
	case 0x2593: return '\xB2';	// ▓
	default: return '?';
	}
}

// The page as text, every cell of every row (a shorter row would leave
// the end of the last page's), rows separated by "\r\n" with none after
// the last, as FTXUI's Screen::ToString: its ResetPosition goes back up
// from there
std::string as_text(const ftxui::Screen &screen)
{
	std::string text;
	for (int y = 0; y < screen.dimy(); ++y) {
		if (y != 0) {
			text += "\r\n";
		}
		for (int x = 0; x < screen.dimx(); ++x) {
			text += cp437_of(screen.CellAt(x, y).character);
		}
	}
	return text;
}

} // namespace ftasklist::detail

int main()
{
	namespace detail = ftasklist::detail;
	// redrawn for good: without a terminal (output to a file, as under
	// sbin/sshd) it would never end and nobody would see it
	if (channels::terminal_of(channels::OUT) == channels::NOT_A_TERMINAL) {
		qos::runtime::println(qos::runtime::stream::err(), "ftasklist: needs a terminal (its output goes to a file)");
		return 1;
	}
	const auto arguments = qos::runtime::arguments();
	std::uint32_t seconds = detail::DEFAULT_SECONDS;
	if (arguments.size() > 1 || (arguments.size() == 1 && std::from_chars(arguments[0].data(),
		arguments[0].data() + arguments[0].size(), seconds).ec != std::errc{}) || seconds == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: ftasklist [SECONDS]");
		return 2;
	}
	const timespec pause{static_cast<time_t>(seconds), 0};
	detail::Sample previous;
	std::string back_to_top = "\f\x1b[?25l";	// the first page: on a cleared terminal, the cursor hidden
	for (;;) {
		detail::Sample now;
		const auto page = detail::page();
		auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(page.columns), ftxui::Dimension::Fixed(page.rows));
		ftxui::Render(screen, detail::page(previous, now));
		qos::runtime::print("{}{}", back_to_top, detail::as_text(screen));
		back_to_top = screen.ResetPosition();
		qos::runtime::stream::out().flush();
		previous = std::move(now);
		nanosleep(&pause, nullptr);
	}
}
