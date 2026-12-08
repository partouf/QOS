#pragma once
// DRAFT (Docs/Ui.md): nothing implements this yet, and it may change until
// milestone 1. The interface of the module ui (Src/modules/ui/): a
// text-mode user interface for programs, retained mode. Plain C++: it
// needs nothing from QOS. Open to programs (link against Output/libui.so);
// programs normally use qos/runtime/ui.h, which wraps these exports in
// classes.
//
// A program describes what it shows: windows holding a tree of widgets,
// each with properties. The module lays them out, draws them, handles the
// focus, the keys, scrolling and editing, and tells the program what the
// user did through events. A program never sees cells, colours, keys or
// the screen: it gives roles (what something means: ACCENT, DANGER, ...),
// size rules (CONTENT, FILL, ...) and texts; the module's theme and layout
// do the rest.
//
// Exports take numbers and texts (the export ABI): widgets are numbered
// handles (Id), properties are named by number, and a value is either a
// number (set_value) or a text (set_text).
//
//   const auto app = ui::open();
//   const auto window = ui::create(app, ui::NO_PARENT, ui::WINDOW);
//   ui::set_text(window, ui::TITLE, "Processes");
//   const auto table = ui::create(app, window, ui::TABLE);
//   ui::set_text(table, ui::COLUMNS, "Number\tName\tCPU %");
//   ui::set_rows(table, 0, "1\tprobed\t3.1\n2\tlua\t0.4\n");
//   ui::present(app);	// drawn now, once for every change since the last
#include <cstdint>
#include <span>
#include <string_view>

namespace ui {

using Id = std::uint32_t;	// an application, a window or a widget
constexpr Id NONE = 0;
constexpr Id NO_PARENT = 0;	// create(): a window has no parent

// The events' topic (qos/modules/events.h): kinds below, key = the
// application, data[0] = the widget, data[1] = what the kind says
constexpr std::string_view TOPIC = "ui";

// ---- Applications ----

// ui::open() -> the calling program's application (made at the first call,
// the same one after), NONE if the module can't take another. It ends with
// the program, with every window and widget it made.
Id open();

// ui::present(app) -> draws every change made since the last present, at
// once (changes are only recorded until then: a table of 500 rows is drawn
// once). The runtime's event loop calls it before it waits.
bool present(Id app);

// ---- Widgets ----

// Kinds (create)
enum Kind : std::uint32_t {
	// top level
	WINDOW = 1,	// a title, a frame, a place on the desktop the module chooses
	DIALOG,		// a modal window: keeps the focus until closed
	// containers: they arrange their children, nobody gives positions
	COLUMN,		// children one below another
	ROW,		// children one beside another
	GRID,		// children by row and column (ROW_INDEX, COLUMN_INDEX)
	SPLIT,		// two children, a divider the user moves
	SCROLL,		// a viewport over one child larger than itself
	GROUP,		// a frame with a title around one child
	TABS,		// children are pages; TITLE of each is its tab
	// showing
	LABEL,
	HEADING,
	PROGRESS,	// VALUE of MAXIMUM, or INDETERMINATE
	METER,		// VALUE of MAXIMUM, WARNING_AT, DANGER_AT
	SPARKLINE,	// a series (set_series): a small chart
	STATUS_BAR,	// TEXT: fields separated by '\t'
	// input
	BUTTON,
	CHECKBOX,
	SWITCH,
	RADIO,		// one of those with the same GROUP_INDEX
	TEXT_FIELD,
	TEXT_AREA,
	NUMBER_FIELD,
	SLIDER,
	// data
	LIST,		// ITEMS: one per line
	TABLE,		// COLUMNS: headers separated by '\t'; rows by set_rows
	TREE,		// nodes: set_node
	// menus
	MENU_BAR,
	MENU,		// a child of a MENU_BAR or a MENU
	MENU_ITEM,	// TEXT, SHORTCUT, CHECKED; a separator if TEXT is empty
	// the escape hatch: cells the program fills itself (a game, a chart)
	CANVAS,
};

// ui::create(app, parent, kind) -> a new widget of the calling program's
// application app, the last child of parent (NO_PARENT for WINDOW and
// DIALOG), NONE if parent can't take it (a LABEL can't have children) or
// the module is full
Id create(Id app, Id parent, std::uint32_t kind);

// ui::destroy(widget) -> removes it and its children (a window: the window)
bool destroy(Id widget);

// ---- Properties ----

enum Property : std::uint32_t {
	// texts (set_text, get_text)
	TITLE = 1,	// a window's, a group's, a tab page's
	TEXT,		// a label's, a button's, a field's content
	PLACEHOLDER,	// a text field's hint while empty
	ITEMS,		// a list's: one item per line
	COLUMNS,	// a table's headers, separated by '\t'; a header may end in
			// ":right" or ":centre" (alignment) and ":12" (fixed width)
	SHORTCUT,	// a menu item's, shown and handled: "Ctrl+Q"
	// numbers (set_value, get_value)
	VALUE = 32,	// progress, meter, slider, number field; a checkbox's 0/1
	MINIMUM,
	MAXIMUM,
	STEP,
	WARNING_AT,	// a meter: its role turns WARNING from here...
	DANGER_AT,	// ...and DANGER from here
	SELECTED_ROW,	// a list's or table's selection (NO_ROW: none)
	SORT_COLUMN,	// a table's sort column, bit 31 = descending; SORT_NONE
	ROLE,		// what it means (Role below): the theme gives it colour
	WIDTH_RULE,	// size rules (Rule below), across...
	HEIGHT_RULE,	// ...and down
	ALIGN,		// within its space (Align below)
	ENABLED,	// 0: shown, but not usable
	VISIBLE,	// 0: not shown, takes no space
	MAX_LENGTH,	// a text field's
	PASSWORD,	// a text field's: shown as dots
	READ_ONLY,	// a text area's
	WRAP,		// a label's: wrap at its width
	INDETERMINATE,	// a progress bar's: busy, no amount
	GROUP_INDEX,	// a radio button's group within its window
	ROW_INDEX,	// a child's place in a GRID
	COLUMN_INDEX,
	EXPANDED,	// a tree node's
	CHECKED,	// a checkbox's, a switch's, a menu item's
};

constexpr std::uint32_t NO_ROW = 0xFFFFFFFF;
constexpr std::uint32_t SORT_NONE = 0xFFFFFFFF;
constexpr std::uint32_t DESCENDING = 1u << 31;

// What something means; the theme decides how that looks
enum Role : std::uint32_t {
	NORMAL = 0,
	MUTED,
	ACCENT,		// the default button, a highlight
	SUCCESS,
	WARNING,
	DANGER,
	HEADER,
};

// Size rules: CONTENT (as large as its content), FILL with a weight (a
// share of what is left), FIXED with a number of cells (the one place cells
// appear: a column of numbers)
constexpr std::uint32_t CONTENT = 0;
constexpr std::uint32_t FILL = 1u << 24;	// FILL | weight
constexpr std::uint32_t FIXED = 2u << 24;	// FIXED | cells
constexpr std::uint32_t RULE_AMOUNT = (1u << 24) - 1;

enum Align : std::uint32_t {
	STRETCH = 0,
	START,
	CENTRE,
	END,
};

// ui::set_text(widget, property, text), ui::set_value(widget, property,
// value) -> false if the widget has no such property
bool set_text(Id widget, std::uint32_t property, std::string_view text);
bool set_value(Id widget, std::uint32_t property, std::uint32_t value);

// ui::get_text(widget, property, out) -> the text's length (it may be
// longer than out: then only out's size is copied); ui::get_value(widget,
// property) -> the number (0 if none)
std::uint32_t get_text(Id widget, std::uint32_t property, std::span<char> out);
std::uint32_t get_value(Id widget, std::uint32_t property);

// ---- Data ----

// ui::set_rows(table, first, rows) -> rows given as text, cells separated
// by '\t', rows by '\n', put at row first on (replacing those there, adding
// past the end); ui::remove_rows(table, first, count); ui::row_count(table)
bool set_rows(Id table, std::uint32_t first, std::string_view rows);
bool remove_rows(Id table, std::uint32_t first, std::uint32_t count);
std::uint32_t row_count(Id table);

// ui::set_series(sparkline, values) -> the values, 32-bit numbers in a
// buffer, the oldest first (as many as fit are shown, the newest)
bool set_series(Id sparkline, std::span<const char> values);

// ui::set_node(tree, node, parent, text) -> a tree's node (numbers the
// program chooses, 0 for the root's children's parent), its text
bool set_node(Id tree, std::uint32_t node, std::uint32_t parent, std::string_view text);

// ---- The canvas, the one place a program draws ----

// ui::draw(canvas, row, column, role, text) -> text at that place of the
// canvas, in a role; ui::clear(canvas). Rows and columns of the canvas,
// never of the screen; the canvas's size: get_value(canvas, CANVAS_WIDTH) and
// get_value(canvas, CANVAS_HEIGHT).
bool draw(Id canvas, std::uint32_t row, std::uint32_t column, std::uint32_t role, std::string_view text);
bool clear(Id canvas);
constexpr std::uint32_t CANVAS_WIDTH = 100;	// get_value only: the canvas's size now
constexpr std::uint32_t CANVAS_HEIGHT = 101;

// ---- Messages and questions ----

// ui::message_box(app, text, buttons) -> a dialog with text and buttons
// (texts separated by '\t'); the answer comes as ACTIVATED with data[1] =
// the button's index. ui::ask(app, text) -> a dialog with a text field;
// ACTIVATED with the field: read it with get_text. Both: the dialog's Id.
Id message_box(Id app, std::string_view text, std::string_view buttons);
Id ask(Id app, std::string_view text);

// ---- Focus ----

// ui::focus(widget) -> it gets the keys (and its window comes to the front)
bool focus(Id widget);

// ---- Events (TOPIC: key = the application, data[0] = the widget) ----

constexpr std::uint32_t ACTIVATED = 1;	// a button, Enter in a field, a list's or table's row (data[1])
constexpr std::uint32_t CHANGED = 2;	// a value changed: data[1] the number (texts: read them)
constexpr std::uint32_t SELECTED = 3;	// data[1] the row or item
constexpr std::uint32_t SORTED = 4;	// data[1] the column | DESCENDING (when the program sorts)
constexpr std::uint32_t CLOSED = 5;	// a window or dialog asked to close (Escape, its close key)
constexpr std::uint32_t KEY = 6;	// a canvas's key, or a shortcut: data[1] = keyboard::key | modifiers << 16

} // namespace ui
