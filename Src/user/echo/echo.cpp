// echo: print the arguments, separated by spaces, followed by a newline
// (like POSIX echo without options). Exits with 0.
#include "qos/user.h"

#include <string_view>

int main()
{
	using namespace std::literals;
	bool first = true;
	for (const std::string_view argument : qos::user::arguments()) {
		if (!first) {
			qos::user::debug_print(" "sv);
		}
		qos::user::debug_print(argument);
		first = false;
	}
	qos::user::debug_print("\n"sv);
	return 0;
}
