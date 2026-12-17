// videoctl: how programs' pictures get onto the screen (the module display).
// "videoctl vsync on" has them change between two of the screen's frames, so
// that they don't tear, "off" at once; until the next boot, then
// etc/display.conf counts. Then shows how it is. Exits with 2, and changes
// nothing, if an argument is wrong.
#include "qos/modules/display.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <string_view>

int main()
{
	using namespace std::literals;
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() != 0) {
		const std::string_view value = arguments.size() == 2 ? std::string_view{arguments[1]} : ""sv;
		if (std::string_view{arguments[0]} != "vsync"sv || (value != "on"sv && value != "off"sv)) {
			qos::runtime::println(qos::runtime::stream::err(), "usage: videoctl [vsync on | off]");
			return 2;
		}
		display::set_vsync(value == "on"sv);
	}
	if (display::Info info; display::info(info)) {
		qos::runtime::println("size {} {}", info.width, info.height);
	} else {
		qos::runtime::println("no pictures: the screen shows VGA text");
	}
	qos::runtime::println("vsync {}", display::vsync() ? "on" : "off");
	return 0;
}
