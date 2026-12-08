// QOS: picolibc's <sys/ioctl.h>, plus struct winsize, as Linux's has it
// (TIOCGWINSZ fills one; ported code such as FTXUI includes only
// <sys/ioctl.h> for both). picolibc keeps struct winsize in <sys/termios.h>.
#pragma once

#include_next <sys/ioctl.h>
#include <sys/termios.h>
