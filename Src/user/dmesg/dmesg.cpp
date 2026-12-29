// dmesg [WORD...]: what QKernel and the modules wrote to COM1 since boot
// (the screen's text and debug::log), as far as the last 64KB kept in
// memory reach (debug::read_log): the boot lines, also on a machine whose
// serial port nobody reads. With words, only the lines that contain one
// of them ("dmesg ahci ata:": the disks). Only for programs of clearances 0
// to 2 (a daemon, or started by one): QKernel ends one of another clearance at
// its first call. Exits with 0.
#include "qos/modules/debug.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dmesg::detail {

// The log as it is kept now
std::string read_all()
{
	const auto end = debug::log_end();
	constexpr std::uint32_t KEPT = 64 * 1024;	// debug.h: the last 64KB
	auto at = end > KEPT ? end - KEPT : 0;
	std::vector<char> part(4096);
	std::string log;
	while (at < end) {
		const auto copied = debug::read_log(at, part);
		if (copied == 0) {	// overwritten meanwhile: on with what is still there
			at += part.size();
			continue;
		}
		log.append(part.data(), copied);
		at += copied;
	}
	return log;
}

} // namespace dmesg::detail

int main()
{
	const auto log = dmesg::detail::read_all();
	const auto words = qos::runtime::arguments();
	auto &out = qos::runtime::stream::out();
	if (words.empty()) {
		out.write(std::string_view{log});
		return 0;
	}
	for (std::size_t at = 0; at < log.size();) {
		const auto newline = log.find('\n', at);
		const auto end = newline == std::string::npos ? log.size() : newline + 1;
		const std::string_view line{log.data() + at, end - at};
		if (std::ranges::any_of(words, [line](const std::string_view word) { return line.contains(word); })) {
			out.write(line);
		}
		at = end;
	}
	return 0;
}
