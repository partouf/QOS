// QOS: picolibc's <sys/ioctl.h>, plus struct winsize and FIOASYNC, as Linux's has them
// (TIOCGWINSZ fills one; ported code such as FTXUI includes only
// <sys/ioctl.h> for both). picolibc keeps struct winsize in <sys/termios.h>.
#pragma once

#include_next <sys/ioctl.h>
#include <sys/termios.h>

// Linux's request for signal-driven I/O on a descriptor: named so ported
// code compiles (nginx's master and worker channels); ioctl refuses it
// (ENOTTY), as every request but TIOCGWINSZ
#ifndef FIOASYNC
#define FIOASYNC 0x5452
#endif
