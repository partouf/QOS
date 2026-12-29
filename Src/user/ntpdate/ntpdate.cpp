// ntpdate [-q] HOST: asks the NTP server HOST (a.b.c.d or a name from
// etc/hosts) for the time over SNTP (UDP port 123), a few times, and sets
// this clock from the answer with the shortest round trip (a step, through
// clock_settime: clearances 0 to 2 only, so run it from probed:
// qos.run("sbin/ntpdate", {"HOST"})). -q only says how far off the clock
// is. Exits with 0 when done, 1 for bad arguments, 2 if HOST isn't known
// or no socket could be opened, 3 without a usable answer, 4 if the clock
// couldn't be set.
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "sntp.h"

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

using namespace std::literals;

namespace ntpdate::detail {

constexpr int QUERIES = 4;
constexpr int ANSWER_TIMEOUT_MS = 1000;
constexpr std::int64_t NANOSECONDS_PER_SECOND = 1'000'000'000;
constexpr std::int64_t NANOSECONDS_PER_MILLISECOND = 1'000'000;

std::int64_t now()
{
	timespec time{};
	clock_gettime(CLOCK_REALTIME, &time);
	return time.tv_sec * NANOSECONDS_PER_SECOND + time.tv_nsec;
}

// A UDP socket connected to HOST port 123, or -1 (said on err)
int socket_to(const std::string_view host)
{
	auto &err = qos::runtime::stream::err();
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo *found = nullptr;
	if (const int error = getaddrinfo(std::string{host}.c_str(), "123", &hints, &found); error != 0) {
		qos::runtime::println(err, "ntpdate: {}: {}", host, gai_strerror(error));
		return -1;
	}
	const int fd = socket(AF_INET, SOCK_DGRAM, 0);
	const timeval timeout{.tv_sec = 0, .tv_usec = ANSWER_TIMEOUT_MS * 1000};
	if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0
		|| connect(fd, found->ai_addr, found->ai_addrlen) != 0) {
		qos::runtime::println(err, "ntpdate: no socket: {}", strerror(errno));
		freeaddrinfo(found);
		if (fd >= 0) {
			close(fd);
		}
		return -1;
	}
	freeaddrinfo(found);
	return fd;
}

// One query: the sample, or none if there was no usable answer in time
std::optional<sntp::Sample> query(const int fd)
{
	const auto sent_at = now();
	const auto request = sntp::request_at(sent_at);
	if (send(fd, request.data(), request.size(), 0) != static_cast<ssize_t>(request.size())) {
		return std::nullopt;
	}
	sntp::Packet answer{};
	// answers to earlier queries that came late are skipped (their origin differs)
	for (;;) {
		const auto received = recv(fd, answer.data(), answer.size(), 0);
		const auto received_at = now();
		if (received < 0) {
			return std::nullopt;
		}
		if (const auto sample = sntp::sample_of(std::span{answer}.first(static_cast<std::size_t>(received)), sent_at,
				received_at)) {
			return sample;
		}
		if (received_at - sent_at > ANSWER_TIMEOUT_MS * NANOSECONDS_PER_MILLISECOND) {
			return std::nullopt;
		}
	}
}

// Nanoseconds as seconds with 6 decimals, with sign
std::string seconds_text(const std::int64_t nanoseconds)
{
	const auto magnitude = nanoseconds < 0 ? -nanoseconds : nanoseconds;
	return fmt::format("{}{}.{:06}", nanoseconds < 0 ? "-"sv : "+"sv, magnitude / NANOSECONDS_PER_SECOND,
		magnitude % NANOSECONDS_PER_SECOND / 1000);
}

} // namespace ntpdate::detail

int main()
{
	namespace detail = ntpdate::detail;
	const auto arguments = qos::runtime::arguments();
	auto &err = qos::runtime::stream::err();
	const bool only_query = !arguments.empty() && arguments[0] == "-q"sv;
	const std::size_t host_at = only_query ? 1 : 0;
	if (arguments.size() != host_at + 1) {
		qos::runtime::println(err, "usage: ntpdate [-q] HOST");
		return 1;
	}
	const auto host = arguments[host_at];
	const int fd = detail::socket_to(host);
	if (fd < 0) {
		return 2;
	}
	std::optional<ntpdate::sntp::Sample> best;
	for (int i = 0; i < detail::QUERIES; ++i) {
		const auto sample = detail::query(fd);
		if (sample && (!best || sample->delay < best->delay)) {
			best = sample;
		}
	}
	close(fd);
	if (!best) {
		qos::runtime::println(err, "ntpdate: {}: no usable answer", host);
		return 3;
	}
	qos::runtime::println("ntpdate: {}: offset {} s, delay {} s, stratum {}", host, detail::seconds_text(best->offset),
		detail::seconds_text(best->delay), best->stratum);
	if (only_query) {
		return 0;
	}
	const auto time = detail::now() + best->offset;
	const timespec as_timespec{.tv_sec = static_cast<time_t>(time / detail::NANOSECONDS_PER_SECOND),
		.tv_nsec = static_cast<long>(time % detail::NANOSECONDS_PER_SECOND)};
	if (clock_settime(CLOCK_REALTIME, &as_timespec) != 0) {
		qos::runtime::println(err, "ntpdate: the clock wasn't set: {}", strerror(errno));
		return 4;
	}
	qos::runtime::println("ntpdate: clock set");
	return 0;
}
