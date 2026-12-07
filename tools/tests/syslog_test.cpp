// Host test of libsyslog's pure parts (Src/user/libraries/syslog; tools/tests/run.sh)
#include "message.h"

#include <cstdio>
#include <string>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

void test_message()
{
	namespace message = syslog::message;
	const message::Timestamp time{.year = 2026, .month = 12, .day = 7, .hour = 1, .minute = 2, .second = 3, .millisecond = 45};
	// RFC 5424's own example 1, with our values: <34>1 2003-10-11T22:14:15.003Z mymachine.example.com su - ID47 - ...
	const auto rfc = message::format({.facility = syslog::Facility::AUTH, .severity = syslog::Severity::CRITICAL,
		.timestamp = message::Timestamp{2003, 10, 11, 22, 14, 15, 3}, .hostname = "mymachine.example.com", .app_name = "su",
		.process = std::nullopt, .message_id = "ID47"}, "'su root' failed for lonvick on /dev/pts/8", 1472);
	check(rfc == "<34>1 2003-10-11T22:14:15.003Z mymachine.example.com su - ID47 - 'su root' failed for lonvick on /dev/pts/8",
		"format: RFC 5424 example 1");
	const auto plain = message::format({.facility = syslog::Facility::USER, .severity = syslog::Severity::INFORMATIONAL,
		.timestamp = time, .hostname = "qos", .app_name = "logger", .process = 7, .message_id = {}}, "hello", 1472);
	check(plain == "<14>1 2026-12-07T01:02:03.045Z qos logger 7 - - hello", "format: user.info");
	const auto nils = message::format({.facility = syslog::Facility::LOCAL7, .severity = syslog::Severity::DEBUG,
		.timestamp = std::nullopt, .hostname = {}, .app_name = {}, .process = std::nullopt, .message_id = {}}, "x", 1472);
	check(nils == "<191>1 - - - - - - x", "format: local7.debug, every field nil");
	const auto spaces = message::format({.facility = syslog::Facility::USER, .severity = syslog::Severity::ERROR,
		.timestamp = std::nullopt, .hostname = "my host", .app_name = "app\tname", .process = 1, .message_id = {}}, "m", 1472);
	check(spaces == "<11>1 - my_host app_name 1 - - m", "format: spaces in header fields become _");
	const std::string long_name(60, 'a');
	const auto cut_name = message::format({.timestamp = std::nullopt, .hostname = "h", .app_name = long_name, .process = std::nullopt, .message_id = {}}, "m", 1472);
	check(cut_name.find(std::string(48, 'a') + " ") != std::string::npos && cut_name.find(std::string(49, 'a')) == std::string::npos,
		"format: app name cut to 48");
	const auto cut = message::format({.timestamp = std::nullopt, .hostname = "h", .app_name = "a", .process = std::nullopt, .message_id = {}}, std::string(100, 'm'), 40);
	check(cut.size() == 40, "format: whole message cut to max_size");
}

} // namespace

int main()
{
	test_message();
	std::printf("syslog: %d checks, %d failed\n", checks, failed);
	return failed;
}
