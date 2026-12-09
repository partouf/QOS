#pragma once
// The standard input's terminal settings as tcsetattr left them
// (terminal.cpp), for the rest of libposix (files.cpp: read and poll on
// fd 0)

namespace qos::posix::terminal {

struct InputTiming {
	bool canonical;		// ICANON: whole lines
	unsigned char minimum;	// VMIN: bytes a read waits for (0: it may give none)
	unsigned char tenths;	// VTIME: how long it waits then, in tenths of a second
};

InputTiming input_timing();

} // namespace qos::posix::terminal
