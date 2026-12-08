#pragma once
// The escape sequences channels' terminals interpret in what programs
// write (a small part of ECMA-48 / VT100, as FTXUI uses to redraw in
// place): a pure parser, fed one byte at a time, keeping its state between
// writes (a sequence may arrive split). Bytes that aren't part of a
// sequence come back as TEXT (control characters too: '\n', '\r', ... are
// the terminal's). Every other sequence (colours, other private modes, ...)
// is read whole and comes back IGNORED, so it never shows as text. Host tests:
// tools/tests/escape_sequences_test.cpp.
#include <cstdint>

namespace channels::escape_sequences {

enum class Kind : std::uint8_t {
	PENDING,		// inside a sequence: nothing yet
	TEXT,			// character
	CURSOR_UP,		// CSI n A: first = n (at least 1)
	CURSOR_DOWN,		// CSI n B
	CURSOR_FORWARD,		// CSI n C
	CURSOR_BACK,		// CSI n D
	CURSOR_POSITION,	// CSI row ; column H (or f): first = row, second = column (from 1)
	ERASE_IN_LINE,		// CSI n K: first = 0 (to the end), 1 (to the cursor) or 2 (all)
	ERASE_IN_DISPLAY,	// CSI n J: the same, for the screen
	CURSOR_HIDE,		// CSI ?25 l (DECTCEM)
	CURSOR_SHOW,		// CSI ?25 h
	IGNORED,		// a sequence read whole, nothing to do
};

struct Action {
	Kind kind = Kind::PENDING;
	char character = 0;
	std::uint32_t first = 0;
	std::uint32_t second = 0;
};

class Parser {
public:
	constexpr Parser() = default;

	// The next byte; what it completes
	Action feed(char byte);

private:
	enum class State : std::uint8_t {
		TEXT,
		ESCAPE,		// after ESC
		CONTROL,	// after ESC [ (CSI): parameters, then the final byte
	};
	static constexpr std::uint32_t MAX_PARAMETERS = 2;
	static constexpr std::uint32_t MAX_VALUE = 9999;
	static constexpr std::uint32_t CURSOR_MODE = 25;	// DECTCEM: the cursor shown

	Action finish(char final_byte);

	State state_ = State::TEXT;
	std::uint32_t parameters_[MAX_PARAMETERS] = {};
	std::uint32_t count_ = 0;	// parameters begun (a ';' begins the next)
	bool is_private_ = false;	// CSI ? ... (modes: ignored)
};

} // namespace channels::escape_sequences
