# ui: a text-mode user interface for QOS programs (design draft)

Status: draft (2026-12-08). Nothing is built; `qos/modules/ui.h` (the
module's interface) and `qos/runtime/ui.h` (what programs use) are drafts
too, so the design can be read as code. Every decision below is open to
change until milestone 1.

## The idea

Programs describe **what** they show, the module does **everything else**.
A program says "a window with a table of processes, a progress bar and two
buttons"; the module lays it out, draws it, keeps it drawn, moves the
focus, scrolls the table, edits the text field, and tells the program only
what the user did ("Stop was pressed", "row 3 was selected", "the name
field now says ...").

So a program never deals with:

- **hardware**: no video memory, no cell attributes, no colour numbers, no
  scan codes, no cursor ports; the module draws cells, as VGA text or in a
  picture, and onto a telnet client's terminal later, without the program
  noticing;
- **minutiae**: no positions in cells, no redrawing, no clipping, no focus
  handling, no keyboard navigation, no scrolling, no text editing, no
  escape sequences;
- **other programs**: each program sees only its own windows.

It is a retained-mode toolkit, in the line of Turbo Vision and the text
modes of modern UI kits: the program builds a tree of widgets, changes
their properties, and handles events. It replaces the need for ncurses in
QOS's own programs (a curses library on top of it stays possible for
ports, see the end).

## What it is not

- Not a terminal emulator: `ui` parses no escape sequences (`channels`'
  terminals do, each an xterm). `channels`' terminals stay as they are, the plain
  console for line-based programs.
- Not a pixel graphics system: everything is a grid of character cells.
  A framebuffer later draws the same cells with a font (more colours,
  Unicode); the interface stays the same.

## Where it runs

A module, `ui` (`Src/modules/ui/`, interface `qos/modules/ui.h`), next to
`channels`, not in it. It owns the screen while **the desktop** is shown; the
terminals of `channels` remain reachable as now. Showing the desktop is one
more key (Alt+F9, open) handled by QKernel's keyboard driver, and the screen
gets one owner at a time (who draws it now, VGA text or a picture;
`channels::cover` and `draw_rows` do this for the module `display`).

Programs reach it through `qos/runtime/ui.h`: C++ classes (`ui::App`,
`ui::Window`, `ui::Table`, ...) over the module's exports, with an event
loop. The exports themselves (handles as numbers, properties by number,
texts) follow the export ABI: integers of at most 32 bits, texts and
buffers, at most 8 argument words.

## The model

### Applications, windows, widgets

- An **application** is one program's part of the desktop; it ends with
  the program (as `channels` forgets a program's connections), with every
  window it made.
- A **window** is a top-level widget: a title, a frame drawn by the module,
  a place on the desktop (the module chooses it; the program may suggest a
  size), and a z-order. A **dialog** is a modal window: it keeps the focus
  until it is closed.
- **Widgets** form a tree inside a window. Each has a numeric handle (a
  `ui::Id`), a kind, and properties.

### Widgets

| Kind | What the program gives | What the user does / gets |
|---|---|---|
| `LABEL` | text, alignment, wrapping, role | reads |
| `HEADING` | text | reads (drawn larger in weight: bright, underlined by a rule) |
| `BUTTON` | text, role (`ACCENT` for the default one) | activates: Enter or Space; event `ACTIVATED` |
| `CHECKBOX`, `SWITCH` | text, checked | toggles; `CHANGED` with the state |
| `RADIO` | text, group | picks one of the group; `CHANGED` |
| `TEXT_FIELD` | text, placeholder, maximum length, password | edits a line (cursor, Home/End, Delete, selection); `CHANGED` while typing (optional), `ACTIVATED` on Enter |
| `TEXT_AREA` | text, read-only | edits or scrolls many lines |
| `NUMBER_FIELD`, `SLIDER` | value, minimum, maximum, step | changes the number; `CHANGED` |
| `PROGRESS` | value, maximum (or indeterminate) | reads; drawn as a bar with block characters |
| `METER` | value, maximum, warning and danger thresholds | reads; the bar takes the role's colour past a threshold |
| `SPARKLINE` | a series of numbers | reads a small chart (block characters ▁▂▃▄▅▆▇█) |
| `LIST` | items (text) | selects (arrows, Page Up/Down, typing a prefix); `SELECTED`, `ACTIVATED` |
| `TABLE` | columns (header, width rule, alignment), rows of cells | scrolls, selects a row, sorts by a column (the module sorts, or tells the program); `SELECTED`, `ACTIVATED`, `SORTED` |
| `TREE` | nodes with parents, expanded or not | expands, collapses, selects; `SELECTED`, `CHANGED` (expanded) |
| `TABS` | pages (each a container) with titles | switches page; `CHANGED` |
| `MENU_BAR`, `MENU`, `MENU_ITEM` | titles, shortcuts, separators, checked items | opens menus (F10 or a key), picks; `ACTIVATED` |
| `STATUS_BAR` | texts in fields | reads |
| `CANVAS` | a grid of cells, in roles not colours | the one place a program draws itself (a game, a chart); gets `KEY` events while focused |

Messages and questions need no widgets of their own: `message_box(text,
buttons)` and `ask(text)` make a dialog and give back the answer as an
event.

### Layout

Containers arrange their children; nobody gives positions in cells.

- `COLUMN` and `ROW`: children one after another, with spacing.
- `GRID`: rows and columns, children placed by row and column.
- `SPLIT`: two panes with a divider the user can move.
- `SCROLL`: a viewport over a child larger than itself.
- `GROUP`: a frame with a title around a child.

Each child has a **size rule** per direction: `CONTENT` (as large as its
content wants), `FIXED` (n cells: the one place sizes in cells appear,
for things like a column of numbers), or `FILL` with a weight (a share of
what is left). Alignment within its space: start, centre, end, stretch.
The module lays out again when the screen size, a text or a rule changes.

### Style: roles, not colours

A program gives **roles**, the meaning of something: `NORMAL`, `MUTED`,
`ACCENT`, `SUCCESS`, `WARNING`, `DANGER`, `SELECTED`, `HEADER`. The
module's **theme** turns roles into what the screen can show: in VGA text
mode, 16 colours and the CP437 box characters; over telnet, ANSI colours;
on a framebuffer later, anything. One theme for the whole desktop (a light
and a dark one to start), so every program looks alike and none can make
itself unreadable.

### Input and focus

- The focused widget gets the keys; the module does the navigation: Tab
  and Shift+Tab between widgets, arrows within lists, tables, trees and
  menus, Enter to activate, Escape to close a dialog or menu, F10 for the
  menu bar.
- Programs get **events**, never raw keys (except a `CANVAS` and keys a
  program registers as shortcuts).
- A key combination of the module's switches windows (Alt+Tab-like,
  open which one: Alt is QKernel's for the terminals).
- The keys come as QKernel's logical key codes (`keyboard::key`), so a USB
  keyboard or another layout changes nothing here.
- Mouse: later (a PS/2 mouse driver); the widgets are made so a pointer can
  be added (every widget knows its rectangle).

### Events

Each application has a mailbox; the module publishes on a topic `ui` with
key = the application, so a program receives only its own:

| Kind | `key` field | `data[0]` | `data[1]` |
|---|---|---|---|
| `ACTIVATED` | the application | the widget | (a list's or table's row) |
| `CHANGED` | the application | the widget | the new value (a number, or 1 if a text: read it with `get_text`) |
| `SELECTED` | the application | the widget | the row or item |
| `SORTED` | the application | the table | the column, and the direction in bit 31 |
| `CLOSED` | the application | the window | |
| `KEY` | the application | the canvas (or 0: a shortcut) | logical key and modifiers |

Events are only notices; the state lives in the module (the text field's
text, the table's selection), read with `get_text`/`get_value` when the
program needs it.

## Efficiency

- **Batched changes**: setting properties only records them; drawing
  happens once per `present()` (the runtime's event loop calls it before it
  waits), so a program that fills a table of 500 rows draws once.
- **Damage tracking**: the module keeps the composed screen as cells and
  redraws only cells that changed (VGA writes are slow: uncached memory).
- **Tables and lists keep their data in the module**, and only the visible
  rows are laid out and drawn; a row is set with one call (cells separated
  by `\t`), many rows with one call too (rows by `\n`).
- Calls are module calls (`INT 0x81`, about 0.17 µs each, measured);
  a table update is one call, not one per cell.

## Over the network

The module knows the composed screen, so it can send changes to a telnet
client as ANSI: move the cursor, set the colour, write the characters, only
where something changed. That is the easy direction (generating, not
parsing). `netterm` then shows the desktop to any terminal (xterm, PuTTY,
Windows Terminal), with its keys coming back as the xterm sequences
`channels` already knows (`key_sequences`), read in reverse.

## Locks (QOS's rule: no lock around a whole module)

- **An application's lock**: its widgets' properties and its event state.
  Programs touch only their own application, so programs on several cores
  don't wait for each other while they build their windows.
- **The desktop's lock**: the windows' order, the focus, the composed
  screen and the damage; held while composing and drawing (`present`), and
  when the keyboard moves the focus.
- Order: an application's lock before the desktop's; never fs or other
  modules while holding either.

## Relation to the rest

- `channels` and its terminals: unchanged; the screen gets a small owner
  arbitration.
- `keyboard` (QKernel): the logical key codes; one more key to show the
  desktop.
- `tasklist` would be its first user: a `TABLE` of programs (sortable),
  `METER`s per core, a `SPARKLINE` of the temperature, a `MENU_BAR`.
- Ports: a curses library on top (a PDCurses backend over `ui`'s `CANVAS`)
  if a port needs curses; ncurses itself, with a terminal emulator, is no
  longer needed for QOS's own programs (`Docs/Ncurses.md`).

## Milestones

1. **The screen and a window**: the module, the desktop key, the screen
   owner arbitration, one window with a frame and title, `LABEL`, `COLUMN`/
   `ROW`, the theme (roles), `present`, the program ending. A test program
   shows a window with two labels.
2. **Input**: focus, `BUTTON`, `CHECKBOX`, `TEXT_FIELD`, events. The test
   program asks for a name and greets.
3. **Data**: `LIST`, `TABLE` (columns, rows, selection, scrolling,
   sorting), `PROGRESS`, `METER`, `SPARKLINE`. `tasklist` moves onto it.
4. **More**: `TABS`, `MENU_BAR`/`MENU`, `TREE`, `TEXT_AREA`, dialogs
   (`message_box`, `ask`), `SPLIT`, `SCROLL`, `GROUP`, `GRID`.
5. **The network**: the desktop over `netterm` as ANSI.
6. Later: a framebuffer backend (Unicode, more colours), the mouse.

## Open questions

1. The key that shows the desktop (Alt+F9?), and the one that switches
   windows.
2. Whether windows can be moved and resized by the user (keys of the
   module) or are placed only by the module (tiled, or centred).
3. Whether the module sorts tables itself (by the cells' text or as
   numbers) or always lets the program sort (the program knows the data).
4. Cells inside the module: 16-bit VGA cells now, or 32-bit (a character
   code and a role) from the start, ready for a framebuffer.
5. The name: `ui`, or something with more character.
