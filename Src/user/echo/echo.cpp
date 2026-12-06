// echo: print the arguments, separated by spaces, followed by a newline
// (like POSIX echo without options), on the standard output. Exits with 0.
#include "qos/runtime/stream.h"
#include "qos/runtime/program.h"

#include <string_view>

int main()
{
	using namespace std::literals;
	auto &out = qos::runtime::stream::out();
	bool first = true;
	for (const std::string_view argument : qos::runtime::arguments()) {
		if (!first) {
			out.write(" "sv);
		}
		out.write(argument);
		first = false;
	}
	out.write("\n"sv);
	return 0;
}
