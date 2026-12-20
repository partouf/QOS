// Host test of libposix's pure name and address parts (Src/user/compat/posix:
// address_text, hosts_file, services; tools/tests/run.sh). The address
// conversions are compared with the host C library's (glibc: Linux's
// behaviour, which QOS copies).
#include "sockets/address_text.h"
#include "sockets/hosts_file.h"
#include "sockets/services.h"

#include <arpa/inet.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

namespace address_text = qos::posix::address_text;

// parse_ipv4 against inet_pton, parse_ipv4_classic against inet_aton,
// format_ipv4 (the parsed address) against inet_ntop
void compare_ipv4(const char *text)
{
	std::array<std::uint8_t, 4> host{};
	const bool host_ok = inet_pton(AF_INET, text, host.data()) == 1;
	const auto ours = address_text::parse_ipv4(text);
	check(ours.has_value() == host_ok && (!host_ok || *ours == host), std::string{"parse_ipv4 like inet_pton: "} + text);

	in_addr classic{};
	const bool classic_ok = inet_aton(text, &classic) != 0;
	const auto ours_classic = address_text::parse_ipv4_classic(text);
	check(ours_classic.has_value() == classic_ok
			&& (!classic_ok || std::memcmp(ours_classic->data(), &classic.s_addr, 4) == 0),
		std::string{"parse_ipv4_classic like inet_aton: "} + text);
	if (host_ok) {
		char host_text[INET_ADDRSTRLEN];
		char our_text[INET_ADDRSTRLEN];
		inet_ntop(AF_INET, host.data(), host_text, sizeof(host_text));
		check(address_text::format_ipv4(*ours, our_text).has_value() && std::string_view{our_text} == host_text,
			std::string{"format_ipv4 like inet_ntop: "} + text);
	}
}

// parse_ipv6 against inet_pton; format_ipv6 against inet_ntop
void compare_ipv6(const char *text)
{
	std::array<std::uint8_t, 16> host{};
	const bool host_ok = inet_pton(AF_INET6, text, host.data()) == 1;
	const auto ours = address_text::parse_ipv6(text);
	check(ours.has_value() == host_ok && (!host_ok || *ours == host), std::string{"parse_ipv6 like inet_pton: "} + text);
	if (host_ok) {
		char host_text[INET6_ADDRSTRLEN];
		char our_text[INET6_ADDRSTRLEN];
		inet_ntop(AF_INET6, host.data(), host_text, sizeof(host_text));
		check(address_text::format_ipv6(*ours, our_text).has_value() && std::string_view{our_text} == host_text,
			std::string{"format_ipv6 like inet_ntop: "} + text + " -> " + host_text + ", ours " + our_text);
	}
}

void test_address_text()
{
	for (const char *text : {"0.0.0.0", "10.0.2.15", "255.255.255.255", "127.0.0.1", "1.2.3.4", "256.1.1.1",
			 "1.2.3", "1.2.3.4.5", "01.2.3.4", "1..2.3", ".1.2.3", "1.2.3.", "", "a.b.c.d", "1.2.3.4 ", " 1.2.3.4",
			 "0x7f.0.0.1", "0x7f000001", "2130706433", "10.1", "10.0.258", "017.0.0.1", "1.2.3.0400", "0x", "08.1.1.1",
			 "4294967295", "4294967296", "1.16777215", "1.16777216", "1.2.65535", "1.2.65536", "1000.1.1.1"}) {
		compare_ipv4(text);
	}
	for (const char *text : {"::", "::1", "1::", "1:2:3:4:5:6:7:8", "fe80::1", "2001:db8::ff00:42:8329",
			 "2001:0db8:0000:0000:0000:ff00:0042:8329", "::ffff:10.0.2.15", "::10.0.2.15", "1:2:3:4:5:6:1.2.3.4",
			 "1:0:0:2:0:0:0:3", "1:0:0:0:2:0:0:3", "0:0:1:0:0:0:0:0", "1:2:3:4:5:6:7::", "::2:3:4:5:6:7:8",
			 "1:0:3:4:5:6:7:8", "1::2::3", ":1::2", "1::2:", "1:2:3:4:5:6:7:8:9", "12345::", "g::", "1:2:3:4:5:6:7",
			 "::ffff:1.2.3", "::1.2.3.4:5", "1:2:3:4:5:6:7:8::", "::0:0:0:0:0:0:0", "ffff::ffff:1.2.3.4", "::ffff:0:1.2.3.4",
			 "0:0:0:0:0:ffff:102:304", "::0.0.1.2", "::1:2"}) {
		compare_ipv6(text);
	}
	char small[8];
	check(!address_text::format_ipv4({255, 255, 255, 255}, small).has_value(), "format_ipv4: too small");
	char exact[8];
	check(address_text::format_ipv4({1, 2, 3, 4}, exact) == 7u && std::string_view{exact} == "1.2.3.4",
		"format_ipv4: exactly fits");
}

void test_hosts_file()
{
	namespace hosts_file = qos::posix::hosts_file;
	const std::string_view text = "# comment\r\n127.0.0.1\tlocalhost  \n\n10.0.2.2 host Gateway  # QEMU\n"
		"::1 localhost ip6-localhost\n1.2.3 broken\n10.0.2.3\n10.0.2.4 other host";
	std::string found;
	std::string_view rest = text;
	int lines = 0;
	for (; !rest.empty(); ++lines) {
		const auto line = hosts_file::read_line(hosts_file::next_line(rest));
		if (line && hosts_file::has_name(*line, "host")) {
			char address[16];
			(void)address_text::format_ipv4(line->address, address);
			found += std::string{address} + "=" + std::string{line->name} + ";";
		}
	}
	check(lines == 8, "hosts: eight lines");
	check(found == "10.0.2.2=host;10.0.2.4=other;", "hosts: host by name and alias: " + found);

	const auto local = hosts_file::read_line("127.0.0.1\tlocalhost  ");
	check(local && local->name == "localhost" && local->aliases.empty(), "hosts: trailing spaces");
	const auto gateway = hosts_file::read_line("10.0.2.2 host Gateway  # QEMU");
	check(gateway && hosts_file::has_name(*gateway, "GATEWAY") && hosts_file::has_name(*gateway, "HoSt")
			&& !hosts_file::has_name(*gateway, "gate") && !hosts_file::has_name(*gateway, "QEMU"),
		"hosts: names without case, not in comments");
	check(!hosts_file::read_line("::1 localhost"), "hosts: IPv6 skipped");
	check(!hosts_file::read_line("10.0.2.3"), "hosts: no name");
	check(!hosts_file::read_line("   # only a comment"), "hosts: comment");
}

void test_services()
{
	namespace services = qos::posix::services;
	check(services::port_of("telnet") == 23, "services: telnet");
	check(services::port_of("80") == 80, "services: a number");
	check(services::port_of("65535") == 65535 && !services::port_of("65536"), "services: the largest port");
	check(!services::port_of("nosuch") && !services::port_of("") && !services::port_of("-1") && !services::port_of("8a"),
		"services: unknown");
	check(services::name_of(514) == "syslog" && services::name_of(5555).empty(), "services: names of ports");
}

} // namespace

int main()
{
	test_address_text();
	test_hosts_file();
	test_services();
	std::printf("names: %d checks, %d failed\n", checks, failed);
	return failed;
}
