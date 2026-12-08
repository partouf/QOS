// fs's log of what it was asked (call_log.h)
#include "call_log.h"

#include "qos/text_line.h"
#include "qos/modules/debug.h"

#include <string_view>

namespace fs::call_log {

void call(const std::string_view what, const std::string_view path, const std::string_view to,
	const std::string_view result)
{
	qos::TextLine line;
	line.add("fs: ").add(what).add(" ").add(path);
	if (!to.empty()) {
		line.add(" -> ").add(to);
	}
	debug::log(line.add(": ").add(result).add("\n").view());
}

} // namespace fs::call_log
