#pragma once
// DRAFT (Docs/Ui.md): nothing implements this yet, and it may change until
// milestone 1. For user programs (Src/user/): windows and widgets on the
// desktop of the module ui, as classes, with an event loop. Over the
// module's exports (qos/modules/ui.h); a program never sees handles,
// property numbers, cells, colours or keys.
//
//   qos::runtime::ui::App app;
//   auto window = app.window("Processes");
//   auto table = window.add<qos::runtime::ui::Table>();
//   table.columns({"Number:right:6", "Name", "CPU %:right:7"});
//   table.height(qos::runtime::ui::Size::fill());
//   auto stop = window.add<qos::runtime::ui::Button>("Stop");
//   stop.role(qos::runtime::ui::Role::DANGER);
//   stop.on_activate([&] { stop_selected(table.selected_row()); });
//   app.every(2000, [&] { table.rows(current_programs()); });
//   return app.run();	// until the last window is closed
//
// Changes are drawn once per turn of the loop (ui::present before it
// waits), so filling a table of 500 rows draws once.
#include "qos/modules/ui.h"

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qos::runtime::ui {

// What something means; the theme of the desktop decides how it looks
enum class Role : std::uint32_t {
	NORMAL = ::ui::NORMAL,
	MUTED = ::ui::MUTED,
	ACCENT = ::ui::ACCENT,
	SUCCESS = ::ui::SUCCESS,
	WARNING = ::ui::WARNING,
	DANGER = ::ui::DANGER,
	HEADER = ::ui::HEADER,
};

enum class Align : std::uint32_t {
	STRETCH = ::ui::STRETCH,
	START = ::ui::START,
	CENTRE = ::ui::CENTRE,
	END = ::ui::END,
};

// How much room a widget takes in one direction
class Size {
public:
	static constexpr Size content() { return Size{::ui::CONTENT}; }
	static constexpr Size fill(std::uint32_t weight = 1) { return Size{::ui::FILL | weight}; }
	static constexpr Size fixed(std::uint32_t cells) { return Size{::ui::FIXED | cells}; }
	constexpr std::uint32_t rule() const { return rule_; }

private:
	explicit constexpr Size(const std::uint32_t rule) : rule_{rule} {}
	std::uint32_t rule_;
};

class App;

// Any widget: a handle into the module, and the application it belongs to.
// Cheap to copy (the widget itself lives in the module).
class Widget {
public:
	Widget(App &app, ::ui::Id id);

	::ui::Id id() const { return id_; }

	Widget &role(Role role);
	Widget &width(Size size);
	Widget &height(Size size);
	Widget &align(Align align);
	Widget &enabled(bool enabled);
	Widget &visible(bool visible);
	void focus();
	void destroy();

protected:
	App &app_;
	::ui::Id id_;
};

// A widget that holds others (a window, a column, a group, ...)
class Container : public Widget {
public:
	using Widget::Widget;

	// A new child of kind T at the end: add<Label>("text"), add<Column>()
	template <typename T, typename... Arguments>
	T add(Arguments &&...arguments);
};

class Column : public Container {
public:
	static constexpr std::uint32_t KIND = ::ui::COLUMN;
	using Container::Container;
};

class Row : public Container {
public:
	static constexpr std::uint32_t KIND = ::ui::ROW;
	using Container::Container;
};

class Group : public Container {
public:
	static constexpr std::uint32_t KIND = ::ui::GROUP;
	Group(App &app, ::ui::Id id, std::string_view title = {});
};

class Window : public Container {
public:
	static constexpr std::uint32_t KIND = ::ui::WINDOW;
	using Container::Container;
	Window &title(std::string_view title);
	// Called when the user asks to close it; by default it closes
	Window &on_close(std::function<void()> handler);
};

class Label : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::LABEL;
	Label(App &app, ::ui::Id id, std::string_view text = {});
	Label &text(std::string_view text);
	Label &wrap(bool wrap);
};

class Heading : public Label {
public:
	static constexpr std::uint32_t KIND = ::ui::HEADING;
	using Label::Label;
};

class Button : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::BUTTON;
	Button(App &app, ::ui::Id id, std::string_view text);
	Button &on_activate(std::function<void()> handler);
};

class Checkbox : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::CHECKBOX;
	Checkbox(App &app, ::ui::Id id, std::string_view text);
	bool checked() const;
	Checkbox &checked(bool checked);
	Checkbox &on_change(std::function<void(bool checked)> handler);
};

class TextField : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::TEXT_FIELD;
	TextField(App &app, ::ui::Id id, std::string_view placeholder = {});
	std::string text() const;
	TextField &text(std::string_view text);
	TextField &password(bool password);
	TextField &max_length(std::uint32_t length);
	TextField &on_change(std::function<void(std::string_view text)> handler);
	TextField &on_enter(std::function<void(std::string_view text)> handler);
};

class Progress : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::PROGRESS;
	using Widget::Widget;
	Progress &value(std::uint32_t value, std::uint32_t maximum);
	Progress &indeterminate();
};

// A bar that turns WARNING and DANGER past its thresholds (a core's load,
// a temperature)
class Meter : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::METER;
	using Widget::Widget;
	Meter &value(std::uint32_t value, std::uint32_t maximum);
	Meter &thresholds(std::uint32_t warning, std::uint32_t danger);
};

class Sparkline : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::SPARKLINE;
	using Widget::Widget;
	Sparkline &values(std::span<const std::uint32_t> values);
};

class List : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::LIST;
	using Widget::Widget;
	List &items(std::span<const std::string> items);
	std::uint32_t selected() const;	// ::ui::NO_ROW: none
	List &on_select(std::function<void(std::uint32_t item)> handler);
	List &on_activate(std::function<void(std::uint32_t item)> handler);
};

// Rows of cells under column headers; scrolls, selects, sorts
class Table : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::TABLE;
	using Widget::Widget;
	// Headers, each with options after ':': "right"/"centre" (alignment), a
	// number (a fixed width); without, the module fits the column
	Table &columns(std::initializer_list<std::string_view> headers);
	// Every row anew (each a list of cells)
	Table &rows(const std::vector<std::vector<std::string>> &rows);
	Table &row(std::uint32_t index, std::initializer_list<std::string_view> cells);
	std::uint32_t row_count() const;
	std::uint32_t selected_row() const;	// ::ui::NO_ROW: none
	// The module sorts by a column's text (numbers as numbers) unless the
	// program takes over with on_sort
	Table &on_sort(std::function<void(std::uint32_t column, bool descending)> handler);
	Table &on_select(std::function<void(std::uint32_t row)> handler);
	Table &on_activate(std::function<void(std::uint32_t row)> handler);
};

class StatusBar : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::STATUS_BAR;
	using Widget::Widget;
	StatusBar &fields(std::initializer_list<std::string_view> fields);
};

// The one place a program draws itself, in its own rows and columns and in
// roles, never in colours or screen positions: a game, a chart
class Canvas : public Widget {
public:
	static constexpr std::uint32_t KIND = ::ui::CANVAS;
	using Widget::Widget;
	std::uint32_t columns() const;
	std::uint32_t rows() const;
	Canvas &clear();
	Canvas &draw(std::uint32_t row, std::uint32_t column, std::string_view text, Role role = Role::NORMAL);
	// The keys while it has the focus: a keyboard::key code and modifiers
	Canvas &on_key(std::function<void(std::uint32_t key, std::uint32_t modifiers)> handler);
};

// The program's part of the desktop: its windows, its handlers, its loop
class App {
public:
	App();	// ui::open
	App(const App &) = delete;
	App &operator=(const App &) = delete;

	Window window(std::string_view title);

	// A dialog with text and buttons; handler gets the button's index
	void message(std::string_view text, std::initializer_list<std::string_view> buttons,
		std::function<void(std::uint32_t button)> handler);
	// A dialog asking for a text; handler gets it (not called if cancelled)
	void ask(std::string_view question, std::function<void(std::string_view answer)> handler);

	// handler every milliseconds, from the loop (a refresh: tasklist)
	void every(std::uint32_t milliseconds, std::function<void()> handler);

	// Draw what changed, wait for events and call the handlers, until the
	// last window is closed or quit(code); returns the code (0 normally)
	int run();
	void quit(int code = 0);

	::ui::Id id() const { return id_; }

	// For the widgets: their handlers, by widget and event kind
	void on(::ui::Id widget, std::uint32_t kind, std::function<void(std::uint64_t data)> handler);

private:
	struct Handler {
		::ui::Id widget;
		std::uint32_t kind;
		std::function<void(std::uint64_t data)> call;
	};
	struct Timer {
		std::uint32_t milliseconds;
		std::uint64_t next;
		std::function<void()> call;
	};
	::ui::Id id_;
	std::vector<Handler> handlers_;	// a vector, not a map: programs have no libstdc++ library
	std::vector<Timer> timers_;
	bool quitting_ = false;
	int code_ = 0;
};

template <typename T, typename... Arguments>
T Container::add(Arguments &&...arguments)
{
	return T{app_, ::ui::create(app_.id(), id_, T::KIND), std::forward<Arguments>(arguments)...};
}

} // namespace qos::runtime::ui
