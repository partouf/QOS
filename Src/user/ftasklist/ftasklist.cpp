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
// Up, Down, PageUp, PageDown, Home and End choose a program; F9 or k ends it
// and what it started, after a question, with sudo's passphrase where the
// caller may not end it (Docs/TasklistKill.md).
// q, Esc or Ctrl+C on its terminal ends it (with the cursor and the
// terminal's modes back as they were). Exits with 0 then, 2 for bad
// arguments, 1 without a terminal (its output to a file, as under
// sbin/sshd: it would never end).
#include <cstdint>

namespace thermal {	// weak: a machine without the device may lack the module
[[gnu::weak]] std::uint32_t count();
[[gnu::weak]] std::int32_t millicelsius(std::uint32_t sensor);
}

#include "ending.h"
#include "keys.h"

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
#include <optional>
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
	bool operator==(const Page &) const = default;
};
Page page()
{
	channels::Size size{80, 25};
	static_cast<void>(channels::size(channels::OUT, size));	// a file: those
	return {static_cast<int>(size.columns), static_cast<int>(size.rows) - 1};
}
constexpr std::uint64_t MEGABYTE = 1024 * 1024;
constexpr std::uint32_t FRAMES_PER_MEGABYTE = 256;
constexpr int OTHER_ROWS = 8;	// of the page, besides the processors' and the programs': title, two lines, the table's frame and head, the last row

// ---- What runs: the same sources as tasklist ----

struct Program {
	programs::Info info;
	programs::Origin origin;
	bool is_running() const { return info.state == programs::INFO_RUNNING; }
};

struct Core {
	std::string label;
	double busy;
};

constexpr std::size_t MEMORY = 3;	// its column

// A row of the table
struct Row {
	std::uint32_t program;	// programs::NONE: its threads'
	std::vector<std::string> cells;
};

struct Sample {
	std::string status;	// the title's right side
	std::vector<Core> cores;
	std::vector<Program> programs;
	std::vector<Row> rows;	// all, whether there is room or not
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
void add_thread_rows(std::vector<Row> &rows, const programs::Info &program,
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
		rows.push_back({programs::NONE, {"", fmt::format("{}", cpu), load, "", fmt::format("  {} {}", ids.size() == 1 ? "thread" : "threads", list)}});
	}
}

Sample take_sample(const Sample &previous)
{
	Sample now;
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
	now.programs = known_programs(previous, now, up);
	const auto &all = now.programs;
	for (const auto &program : all) {
		now.cycles.emplace_back(program.info.number, program.info.cycles);
	}
	const bool has_previous = previous.tsc != 0 && now.tsc > previous.tsc;
	const double interval = has_previous ? static_cast<double>(now.tsc - previous.tsc) : 1;

	now.status = fmt::format("up {}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60);
	if (qos::runtime::has_module("thermal") && thermal::count() != 0 && thermal::millicelsius(0) != thermal::NO_TEMPERATURE) {
		now.status += fmt::format("   {:.1f} C", thermal::millicelsius(0) / 1000.0);
	}
	now.status += fmt::format("   {} of {} MB free", memory::free_frames() / FRAMES_PER_MEGABYTE,
		memory::usable_frames() / FRAMES_PER_MEGABYTE);

	std::vector<double> busy_of(processors, 0.0);
	for (std::uint32_t cpu = 0; cpu < processors; ++cpu) {
		const double busy = has_previous && cpu < previous.halted.size()
			? std::clamp(1.0 - static_cast<double>(now.halted[cpu] - previous.halted[cpu]) / interval, 0.0, 1.0) : 0.0;
		busy_of[cpu] = busy;
		now.cores.push_back({fmt::format("CPU {} {:<8} ", cpu,
			cpu == 0 ? "kernel"sv : cpus::is_shared(cpu) ? "shared"sv : "own core"sv), busy});
	}

	std::vector<Branch> tree;
	add_branches(tree, all, programs::NONE, 0);
	for (const auto &branch : tree) {
		const auto &info = branch.program->info;
		const auto before = std::find_if(previous.cycles.begin(), previous.cycles.end(),
			[&info](const auto &seen) { return seen.first == info.number; });
		const auto cycles_before = before != previous.cycles.end() ? before->second : 0;	// new since: all it used
		const auto percent = has_previous && info.cycles >= cycles_before
			? fmt::format("{:.1f}", static_cast<double>(info.cycles - cycles_before) / interval * 100) : "-"s;
		now.rows.push_back({info.number, {fmt::format("{}", info.number), fmt::format("{}", info.cpu), percent,
			branch.program->is_running() ? fmt::format("{}K", info.memory_bytes / 1024) : "-"s, command_text(branch)}});
		if (branch.program->is_running()) {
			add_thread_rows(now.rows, info, busy_of);
		}
	}
	return now;
}

// ---- What is chosen ----

struct View {
	std::uint32_t selected = programs::NONE;	// the program's number
	std::size_t place = 0;	// its row
	std::size_t top = 0;	// the first row shown
	std::size_t room = 1;	// rows shown
	std::uint32_t asked = programs::NONE;	// the program the question is about
	std::string message;	// the last answer
};

const Program *program_of(const Sample &sample, const std::uint32_t number)
{
	const auto found = std::ranges::find(sample.programs, number, [](const Program &program) { return program.info.number; });
	return found != sample.programs.end() ? &*found : nullptr;
}

// Row place, or the nearest before it, that is a program's
void select(View &view, const Sample &sample, std::size_t place)
{
	if (sample.rows.empty()) {
		view.selected = programs::NONE;
		return;
	}
	place = std::min(place, sample.rows.size() - 1);
	while (place != 0 && sample.rows[place].program == programs::NONE) {
		--place;
	}
	view.place = place;
	view.selected = sample.rows[place].program;
}

// The rows after a new sample or another size: the same program stays
// selected, and visible
void settle(View &view, const Sample &sample, const Page size)
{
	view.room = static_cast<std::size_t>(std::max(size.rows - static_cast<int>(sample.cores.size()) - OTHER_ROWS, 1));
	const auto row = std::ranges::find(sample.rows, view.selected, &Row::program);
	select(view, sample, row != sample.rows.end() && view.selected != programs::NONE
		? static_cast<std::size_t>(row - sample.rows.begin()) : view.place);
	const auto last_top = sample.rows.size() > view.room ? sample.rows.size() - view.room : 0;
	view.top = std::min(std::clamp(view.top, view.place >= view.room ? view.place - view.room + 1 : 0, view.place), last_top);
}

void move(View &view, const Sample &sample, const keys::Kind key)
{
	const auto count = sample.rows.size();
	switch (key) {
	case keys::Kind::UP: select(view, sample, view.place == 0 ? 0 : view.place - 1); break;
	case keys::Kind::DOWN:
		for (auto place = view.place + 1; place < count; ++place) {
			if (sample.rows[place].program != programs::NONE) {
				select(view, sample, place);
				break;
			}
		}
		break;
	case keys::Kind::PAGE_UP: select(view, sample, view.place < view.room ? 0 : view.place - view.room); break;
	case keys::Kind::PAGE_DOWN: select(view, sample, view.place + view.room); break;
	case keys::Kind::HOME: select(view, sample, 0); break;
	case keys::Kind::END: select(view, sample, count); break;
	default: break;
	}
}

// Whether program is number, or was started from it
bool ends_with(const Sample &sample, const std::uint32_t number, const std::uint32_t program)
{
	for (const auto *at = program_of(sample, program); at != nullptr && at->is_running(); at = program_of(sample, at->origin.parent)) {
		if (at->info.number == number) {
			return true;
		}
		if (at->origin.parent >= at->info.number) {
			break;
		}
	}
	return false;
}

std::string question(const Sample &sample, const std::uint32_t number, const Page size)
{
	constexpr std::size_t LEAST = 8;
	const auto *program = program_of(sample, number);
	std::string command{program != nullptr ? program->origin.command_view() : ""sv};
	const auto others = std::ranges::count_if(sample.programs, [&](const Program &other) {
		return other.info.number != number && ends_with(sample, number, other.info.number);
	});
	const auto before = fmt::format("End {} ", number);
	const auto after = fmt::format("{}{}?  y: yes  n: no", others == 0 ? ""s : fmt::format(" and {} started from it", others),
		ends_with(sample, number, qos::runtime::program_number()) ? " (ftasklist too)" : "");
	const auto columns = static_cast<std::size_t>(size.columns);
	const auto used = before.size() + after.size() + 1;	// the row starts with a space
	command.resize(std::min(command.size(), std::max(LEAST, columns > used ? columns - used : 0)));
	return before + command + after;
}

// ---- The page, in FTXUI's elements ----

ftxui::Element draw(const Sample &sample, const View &view, const Page size)
{
	ftxui::Elements cores;
	for (const auto &core : sample.cores) {
		cores.push_back(ftxui::hbox({
			ftxui::text(core.label),
			ftxui::gauge(static_cast<float>(core.busy)) | ftxui::flex,
			ftxui::text(fmt::format(" {:5.1f}%", core.busy * 100)),
		}));
	}
	std::vector<std::vector<std::string>> rows{{"Number", "CPU", "CPU %", "Memory", "Command"}};
	const auto shown = std::min(view.room, sample.rows.size() - view.top);
	for (const auto &row : std::span{sample.rows}.subspan(view.top, shown)) {
		rows.push_back(row.cells);
	}
	std::size_t memory_width = rows[0][MEMORY].size();
	for (const auto &row : sample.rows) {	// all: the column stays as wide while scrolling
		memory_width = std::max(memory_width, row.cells[MEMORY].size());
	}
	for (auto &row : rows) {
		row[MEMORY].insert(0, memory_width - row[MEMORY].size(), ' ');
	}
	std::string last = view.asked != programs::NONE ? question(sample, view.asked, size) : view.message;
	if (last.empty()) {
		last = "Up/Down: choose  F9, k: end  q: quit";
		if (shown < sample.rows.size()) {
			last += fmt::format("  (rows {}-{} of {})", view.top + 1, view.top + shown, sample.rows.size());
		}
	}
	ftxui::Table table{rows};
	table.SelectAll().Border(ftxui::LIGHT);
	table.SelectRow(0).Decorate(ftxui::bold);
	table.SelectRow(0).SeparatorHorizontal(ftxui::LIGHT);
	table.SelectAll().SeparatorVertical(ftxui::LIGHT);
	if (view.selected != programs::NONE) {
		table.SelectRow(static_cast<int>(view.place - view.top) + 1).DecorateCells(ftxui::inverted);
	}

	return ftxui::vbox({
		ftxui::hbox({ftxui::text(" ftasklist ") | ftxui::bold, ftxui::filler(), ftxui::text(sample.status + " ")}),
		ftxui::separator(),
		ftxui::vbox(std::move(cores)),
		ftxui::separator(),
		table.Render(),
		ftxui::filler(),
		ftxui::text(" " + last),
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

// The page as text (reverse is the one attribute kept), every cell of every row (a shorter row would leave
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
		bool is_reverse = false;
		for (int x = 0; x < screen.dimx(); ++x) {
			const auto &cell = screen.CellAt(x, y);
			if (cell.inverted != is_reverse) {
				is_reverse = cell.inverted;
				text += is_reverse ? "\x1b[7m" : "\x1b[27m";
			}
			text += text_of(cell.character);
		}
		if (is_reverse) {
			text += "\x1b[27m";
		}
	}
	return text;
}

} // namespace ftasklist::detail

namespace ftasklist::detail {

constexpr std::uint32_t LOOKS_PER_SECOND = 10;	// at the keyboard, between two pages
constexpr char CONTROL_C = 0x03;

// The keyboard's next key; nullopt if none was typed since the last look
std::optional<keys::Key> next_key(keys::Reader &reader)
{
	const auto waiting = channels::available(channels::IN);
	const bool has_more = waiting != 0 && waiting != channels::NO_MODES;
	if (has_more) {
		std::string typed(waiting, '\0');
		const auto read = channels::read(channels::IN, typed);
		typed.resize(read == channels::NO_MODES ? 0 : read);
		reader.add(typed);
	}
	const auto key = reader.next();
	return key || has_more ? key : reader.give_up_waiting();
}

enum class After : std::uint8_t { NOTHING, DRAW, DRAW_CLEARED, QUIT };

// What a key does; modes: the terminal's outside ftasklist
After act_on(const keys::Key key, View &view, const Sample &sample, const std::uint32_t modes)
{
	using keys::Kind;
	const char c = key.kind == Kind::CHARACTER ? key.character : 0;
	if (c == CONTROL_C) {
		return After::QUIT;
	}
	if (view.asked != programs::NONE) {
		const bool is_yes = c == 'y' || c == 'Y';
		if (!is_yes && c != 'n' && c != 'N' && key.kind != Kind::ESCAPE) {
			return After::NOTHING;
		}
		const auto number = std::exchange(view.asked, programs::NONE);
		if (!is_yes) {
			return After::DRAW;
		}
		const auto *program = program_of(sample, number);
		const auto outcome = ending::end(number, program != nullptr ? program->origin.command_view() : ""sv, modes);
		view.message = outcome.message;
		return outcome.has_used_terminal ? After::DRAW_CLEARED : After::DRAW;
	}
	if (c == 'q' || c == 'Q' || key.kind == Kind::ESCAPE) {
		return After::QUIT;
	}
	view.message.clear();
	if (c == 'k' || key.kind == Kind::F9) {
		const auto *program = program_of(sample, view.selected);
		if (program != nullptr && program->is_running()) {
			view.asked = view.selected;
		} else if (program != nullptr) {
			view.message = fmt::format("{}: has ended already", view.selected);
		}
	} else {
		move(view, sample, key.kind);
	}
	return After::DRAW;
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
	constexpr std::string_view CLEARED = "\f\x1b[?25l";	// the first page: on a cleared terminal, the cursor hidden
	const timespec look{0, static_cast<long>(1'000'000'000 / detail::LOOKS_PER_SECOND)};
	detail::Sample sample;
	detail::View view;
	ftasklist::keys::Reader reader;
	std::string back_to_top{CLEARED};
	detail::Page drawn{};
	for (auto after = detail::After::DRAW; after != detail::After::QUIT;) {
		sample = detail::take_sample(sample);
		after = detail::After::DRAW;
		for (std::uint32_t looks = 0; looks < seconds * detail::LOOKS_PER_SECOND && after != detail::After::QUIT;) {
			if (after != detail::After::NOTHING) {
				const auto page = detail::page();
				if (after == detail::After::DRAW_CLEARED || page != drawn) {
					back_to_top = CLEARED;
				}
				drawn = page;
				detail::settle(view, sample, page);
				auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(page.columns), ftxui::Dimension::Fixed(page.rows));
				ftxui::Render(screen, detail::draw(sample, view, page));
				qos::runtime::print("{}{}", back_to_top, detail::as_text(screen));
				back_to_top = screen.ResetPosition();
				qos::runtime::stream::out().flush();
				after = detail::After::NOTHING;
			}
			if (const auto key = is_keyboard ? detail::next_key(reader) : std::nullopt) {
				after = detail::act_on(*key, view, sample, modes);
				if (after == detail::After::DRAW_CLEARED) {
					sample = detail::take_sample(sample);
				}
				continue;
			}
			nanosleep(&look, nullptr);
			++looks;
		}
	}
	static_cast<void>(channels::set_mode(channels::IN, modes));
	qos::runtime::print("\x1b[?25h\n");	// the cursor back, below the page
	qos::runtime::stream::out().flush();
	return 0;
}
