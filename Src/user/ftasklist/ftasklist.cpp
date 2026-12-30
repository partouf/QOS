// ftasklist [SECONDS]: tasklist drawn with FTXUI (the port ftxui:
// Docs/Ui.md), redrawn every SECONDS (default 2) for good. FTXUI lays out
// the page (a title bar, a gauge per core, a table of programs with
// borders) into its own grid of cells; the grid goes to the terminal as
// text, in UTF-8 (channels shows the box and block characters with its
// font's: Src/modules/channels/unicode.h). Redrawn in place as FTXUI does:
// the terminal cleared once ('\f'), then each page over the last one,
// after Screen::ResetPosition (back to the first row: "\r", cursor up;
// channels' terminals follow it, Src/modules/channels/grid.h).
// The programs are a tree: each under the one that started it (RUN,
// posix_spawn) or that it is a copy of (fork), by its command: for a Linux
// program what it runs since its last exec. One that ended stays for
// ENDED_SECONDS, so that a short one is seen too.
// q, Esc or Ctrl+C on its terminal ends it (with the cursor and the
// terminal's modes back as they were). Exits with 0 then, 2 for bad
// arguments, 1 without a terminal (its output to a file, as under
// sbin/sshd: it would never end).
#include <cstdint>

namespace thermal {	// weak: a machine without the device may lack the module
[[gnu::weak]] std::uint32_t count();
[[gnu::weak]] std::int32_t millicelsius(std::uint32_t sensor);
}

#include "qos/modules/channels.h"
#include "qos/modules/cpus.h"
#include "qos/modules/memory.h"
#include "qos/modules/programs.h"
#include "qos/modules/threads.h"
#include "qos/modules/thermal.h"
#include "qos/runtime/records.h"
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
#include <iterator>
#include <span>
#include <map>
#include <string>
#include <string_view>
#include <time.h>
#include <utility>
#include <vector>

namespace ftasklist::detail {

using namespace std::literals;

constexpr std::uint32_t DEFAULT_SECONDS = 2;
constexpr std::int64_t ENDED_SECONDS = 10;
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
constexpr std::uint32_t FRAMES_PER_MEGABYTE = 256;
constexpr int OTHER_ROWS = 7;	// of the page, besides the processors' and the programs': title, two lines, the table's frame and head

// ---- What runs: the same sources as tasklist ----

struct Sample {
	std::uint64_t tsc = 0;
	std::vector<std::uint64_t> halted;
	std::vector<std::pair<std::uint32_t, std::uint64_t>> cycles;	// program number, its cycles
	std::vector<std::pair<std::uint32_t, std::int64_t>> ended;	// program number, when it was first seen so (uptime)
};

std::int64_t uptime_seconds()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec;
}

struct Program {
	programs::Info info;
	programs::Origin origin;
	bool is_running() const { return info.state == programs::INFO_RUNNING; }
};

// The programs that run and those that ended lately, by number. What had
// ended before the first page (a previous without a time) is old.
std::vector<Program> known_programs(const Sample &previous, Sample &now, const std::int64_t up)
{
	std::vector<Program> found;
	const auto places = programs::places();
	for (std::uint32_t index = 0; index < places; ++index) {
		Program program{};
		if (!programs::info(index, program.info) || !programs::origin(program.info.number, program.origin)) {
			continue;
		}
		if (!program.is_running()) {
			const auto before = std::ranges::find(previous.ended, program.info.number, &std::pair<std::uint32_t, std::int64_t>::first);
			const auto since = before != previous.ended.end() ? before->second : previous.tsc == 0 ? up - ENDED_SECONDS : up;
			now.ended.emplace_back(program.info.number, since);
			if (up - since >= ENDED_SECONDS) {
				continue;
			}
		}
		found.push_back(program);
	}
	std::ranges::sort(found, {}, [](const Program &program) { return program.info.number; });
	return found;
}

// A program's place in the tree
struct Branch {
	const Program *program;
	std::uint32_t depth;
};

// parent's programs, each followed by its own. Each number is higher than its
// parent's, so this ends.
void add_branches(std::vector<Branch> &tree, const std::vector<Program> &all, const std::uint32_t parent, const std::uint32_t depth)
{
	const auto is_listed = [&all](const std::uint32_t number) {
		return std::ranges::any_of(all, [number](const Program &program) { return program.info.number == number; });
	};
	for (const auto &program : all) {
		const auto above = is_listed(program.origin.parent) && program.origin.parent < program.info.number
			? program.origin.parent : programs::NONE;	// its starter is gone: at the top
		if (above == parent) {
			tree.push_back({&program, depth});
			add_branches(tree, all, program.info.number, depth + 1);
		}
	}
}

std::string command_text(const Branch &branch)
{
	const auto &[info, origin] = *branch.program;
	std::string text;
	if (branch.depth != 0) {
		text = std::string((branch.depth - 1) * 2, ' ') + "└ ";
	}
	text += origin.command_view();
	if (origin.is_copy != 0) {
		text += " (fork)";
	}
	if (!branch.program->is_running()) {
		text += fmt::format(" [ended: {}]", info.exit_code);
	}
	return text;
}

// Below a program: its threads on other cores than its main thread, a row
// per core ("threads 3, 5"), with that core's load when the core is theirs
// alone (a shared core's load is everyone's on it)
void add_thread_rows(std::vector<std::vector<std::string>> &rows, const programs::Info &program,
	const std::span<const double> busy_of)
{
	std::map<std::uint32_t, std::vector<std::uint32_t>> by_core;
	threads::ThreadInfo thread{};
	for (std::uint32_t index = 0; threads::info(program.number, index, thread); ++index) {
		if (thread.state == threads::THREAD_RUNNING && thread.cpu != program.cpu) {
			by_core[thread.cpu].push_back(thread.id);
		}
	}
	for (auto &[cpu, ids] : by_core) {
		std::ranges::sort(ids);
		std::string list;
		for (const auto id : ids) {
			list += (list.empty() ? "" : ", ") + fmt::format("{}", id);
		}
		const auto load = cpu < busy_of.size() && !cpus::is_shared(cpu) ? fmt::format("{:.1f}", busy_of[cpu] * 100) : "shared"s;
		rows.push_back({"", fmt::format("{}", cpu), load, "", fmt::format("  {} {}", ids.size() == 1 ? "thread" : "threads", list)});
	}
}

// ---- The page, in FTXUI's elements ----

ftxui::Element page(const Page size, const Sample &previous, Sample &now)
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
	const auto up = uptime_seconds();
	const auto all = known_programs(previous, now, up);
	for (const auto &program : all) {
		now.cycles.emplace_back(program.info.number, program.info.cycles);
	}
	const bool has_previous = previous.tsc != 0 && now.tsc > previous.tsc;
	const double interval = has_previous ? static_cast<double>(now.tsc - previous.tsc) : 1;

	std::string status = fmt::format("up {}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60);
	if (qos::runtime::has_module("thermal") && thermal::count() != 0 && thermal::millicelsius(0) != thermal::NO_TEMPERATURE) {
		status += fmt::format("   {:.1f} C", thermal::millicelsius(0) / 1000.0);
	}
	status += fmt::format("   {} of {} MB free", memory::free_frames() / FRAMES_PER_MEGABYTE,
		memory::usable_frames() / FRAMES_PER_MEGABYTE);

	ftxui::Elements cores;
	std::vector<double> busy_of(processors, 0.0);
	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		const double busy = has_previous && cpu < previous.halted.size()
			? std::clamp(1.0 - static_cast<double>(now.halted[cpu] - previous.halted[cpu]) / interval, 0.0, 1.0) : 0.0;
		busy_of[cpu] = busy;
		cores.push_back(ftxui::hbox({
			ftxui::text(fmt::format("CPU {} {:<8} ", cpu,
				cpu == 0 ? "kernel"sv : cpus::is_shared(cpu) ? "shared"sv : "own core"sv)),
			ftxui::gauge(static_cast<float>(busy)) | ftxui::flex,
			ftxui::text(fmt::format(" {:5.1f}%", busy * 100)),
		}));
	}

	std::vector<std::vector<std::string>> rows{{"Number", "CPU", "CPU %", "Memory", "Command"}};
	std::vector<Branch> tree;
	add_branches(tree, all, programs::NONE, 0);
	// without room for all, the ended ones go first; then the last say how many more
	const auto room = static_cast<std::size_t>(std::max(size.rows - static_cast<int>(processors) - OTHER_ROWS, 1));
	while (tree.size() > room) {
		// the first one that has none under it
		auto ended = tree.begin();
		while (ended != tree.end() && (ended->program->is_running()
			|| (std::next(ended) != tree.end() && std::next(ended)->depth > ended->depth))) {
			++ended;
		}
		if (ended == tree.end()) {
			break;
		}
		tree.erase(ended);
	}
	const auto shown = tree.size() > room ? room - 1 : tree.size();
	for (const auto &branch : std::span{tree}.first(shown)) {
		const auto &info = branch.program->info;
		const auto before = std::find_if(previous.cycles.begin(), previous.cycles.end(),
			[&info](const auto &seen) { return seen.first == info.number; });
		const auto cycles_before = before != previous.cycles.end() ? before->second : 0;	// new since: all it used
		const auto percent = has_previous && info.cycles >= cycles_before
			? fmt::format("{:.1f}", static_cast<double>(info.cycles - cycles_before) / interval * 100) : "-"s;
		rows.push_back({fmt::format("{}", info.number), fmt::format("{}", info.cpu), percent,
			branch.program->is_running() ? fmt::format("{}K", info.memory_bytes / 1024) : "-"s, command_text(branch)});
		if (branch.program->is_running()) {
			add_thread_rows(rows, info, busy_of);
		}
	}
	if (shown < tree.size()) {
		rows.push_back({"", "", "", "", fmt::format("and {} more", tree.size() - shown)});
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

// ---- Cells to text ----

// A cell's character as UTF-8, as FTXUI has it (the terminal takes UTF-8:
// channels shows the box and block characters with the font's own); an
// empty one, the second half of a wide character, as a space
std::string_view text_of(const std::string &character)
{
	return character.empty() ? std::string_view{" "} : std::string_view{character};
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
			text += text_of(screen.CellAt(x, y).character);
		}
	}
	return text;
}

} // namespace ftasklist::detail

namespace ftasklist::detail {

constexpr std::uint32_t LOOKS_PER_SECOND = 10;	// at the keyboard, between two pages
constexpr char ESCAPE = 0x1B;
constexpr char CONTROL_C = 0x03;

// Whether a key that ends it was typed (q, Esc alone, Ctrl+C); what else
// was typed (arrows: Esc and more) is taken and dropped
bool is_asked_to_end()
{
	const auto waiting = channels::available(channels::IN);
	if (waiting == 0 || waiting == channels::NO_MODES) {
		return false;
	}
	std::string typed(waiting, '\0');
	const auto read = channels::read(channels::IN, typed);
	typed.resize(read == channels::NO_MODES ? 0 : read);
	if (typed.size() == 1 && typed[0] == ESCAPE) {
		return true;
	}
	return typed.find_first_of(std::string_view{"qQ\x03"}) != std::string::npos
		&& typed.find(ESCAPE) == std::string::npos;
}

// A page's pause, looking at the keyboard meanwhile: whether to end
bool wait_or_end(const std::uint32_t seconds)
{
	const timespec look{0, static_cast<long>(1'000'000'000 / LOOKS_PER_SECOND)};
	for (std::uint32_t i = 0; i < seconds * LOOKS_PER_SECOND; ++i) {
		if (is_asked_to_end()) {
			return true;
		}
		nanosleep(&look, nullptr);
	}
	return is_asked_to_end();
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
	// single keys at once (q, Esc, Ctrl+C), not lines; put back at the end
	const auto modes = channels::mode(channels::IN);
	const bool is_keyboard = modes != channels::NO_MODES
		&& channels::set_mode(channels::IN, modes & ~(channels::MODE_CANONICAL | channels::MODE_ECHO));
	detail::Sample previous;
	std::string back_to_top = "\f\x1b[?25l";	// the first page: on a cleared terminal, the cursor hidden
	for (;;) {
		detail::Sample now;
		const auto page = detail::page();
		auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(page.columns), ftxui::Dimension::Fixed(page.rows));
		ftxui::Render(screen, detail::page(page, previous, now));
		qos::runtime::print("{}{}", back_to_top, detail::as_text(screen));
		back_to_top = screen.ResetPosition();
		qos::runtime::stream::out().flush();
		previous = std::move(now);
		if (is_keyboard) {
			if (detail::wait_or_end(seconds)) {
				break;
			}
		} else {
			const timespec pause{static_cast<time_t>(seconds), 0};
			nanosleep(&pause, nullptr);
		}
	}
	static_cast<void>(channels::set_mode(channels::IN, modes));
	qos::runtime::print("\x1b[?25h\n");	// the cursor back, below the page
	qos::runtime::stream::out().flush();
	return 0;
}
