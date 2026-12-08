// keytest: the terminal in raw mode (termios: ICANON and ECHO off), what
// each key sends printed as hex, until q (Docs/Ncurses.md, "The key
// sequences"). Plain POSIX, as a port would do it: tcsetattr, poll with a
// time limit on the standard input, read. Restores the terminal at the end.
// Exits with 0 after q, 1 if the terminal can't be set.
#include <poll.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

#include <cstdint>
#include <string>

int main()
{
	termios saved{};
	if (tcgetattr(0, &saved) != 0) {
		std::fprintf(stderr, "keytest: no terminal\n");
		return 1;
	}
	termios raw = saved;
	raw.c_lflag &= ~(ICANON | ECHO);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	if (tcsetattr(0, TCSANOW, &raw) != 0) {
		std::fprintf(stderr, "keytest: can't set raw mode\n");
		return 1;
	}
	std::printf("keytest: raw mode, press keys, q ends\n");
	std::fflush(stdout);
	bool done = false;
	while (!done) {
		pollfd input{0, POLLIN, 0};
		if (poll(&input, 1, 5000) == 0) {
			std::printf("keytest: nothing for 5 s\n");
			std::fflush(stdout);
			continue;
		}
		char bytes[32];
		const auto count = read(0, bytes, sizeof(bytes));
		std::string line = "keytest:";
		for (ssize_t i = 0; i < count; ++i) {
			char hex[8];
			std::snprintf(hex, sizeof(hex), " %02x", static_cast<unsigned char>(bytes[i]));
			line += hex;
			done = done || bytes[i] == 'q';
		}
		std::printf("%s\n", line.c_str());
		std::fflush(stdout);
	}
	tcsetattr(0, TCSANOW, &saved);
	return 0;
}
