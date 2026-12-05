#pragma once

// The screen shared by several processors (QKernel, Src/cpp/kernel/screen.cpp;
// Docs/SMP.md, milestone 3). vga_print and the others (qos/vga.h, shared
// with stage 2) have no lock of their own: code that prints while other
// processors may print too holds a Line for the whole line, so no other
// processor's output lands in the middle of it.
//
//   {
//       const qos::screen::Line line;
//       vga_print("CPU 0x"sv);
//       vga_printhex(number, 2);
//       vga_putchar('\n');
//   }
//
// A Line can be taken again by the processor that holds it (a function
// that prints a line, called inside another Line); interrupts are off
// while it is held. Output from the boot processor while it is the only
// one running needs no Line. The serial copy of a Line's output is sent
// after the Line ends (qos/kernel/serial_port.h).

#include "qos/qos.h"
#include "qos/interrupts.h"

namespace qos::screen {

class Line {
public:
	Line();
	~Line();
	Line(const Line &) = delete;
	Line &operator=(const Line &) = delete;

private:
	interrupts::Off off_;	// first: constructed before the screen is taken
};

// For a line printed just before the processor halts (an exception): take
// the screen unless another processor keeps it for longer than a short
// wait (then print anyway: it may be stuck). Whether it was taken; if so,
// give it back with release_after_halt_line before halting, which also
// releases the Lines this processor had open when it faulted.
QOS_CALL bool take_for_halt_line();
QOS_CALL void release_after_halt_line(bool taken);

// Whether the processor that calls it holds a Line
QOS_CALL bool is_held_here();

} // namespace qos::screen
