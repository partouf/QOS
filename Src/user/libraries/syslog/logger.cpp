// The Logger (see syslog/syslog.h): a client socket of netsockets to the
// server; each message gets the time (UTC, the C library's clock) and the
// program's number (getpid) and is formatted by message.h; one longer than
// a datagram goes as several messages, in order, with the same header.
#include "syslog/syslog.h"
#include "message.h"

#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace syslog::logger::detail {

constexpr std::int64_t NANOSECONDS_PER_MILLISECOND = 1000000;

std::optional<message::Timestamp> now()
{
	timespec time{};
	tm parts{};
	if (clock_gettime(CLOCK_REALTIME, &time) != 0 || gmtime_r(&time.tv_sec, &parts) == nullptr) {
		return std::nullopt;
	}
	return message::Timestamp{.year = static_cast<std::uint16_t>(parts.tm_year + 1900),
		.month = static_cast<std::uint8_t>(parts.tm_mon + 1), .day = static_cast<std::uint8_t>(parts.tm_mday),
		.hour = static_cast<std::uint8_t>(parts.tm_hour), .minute = static_cast<std::uint8_t>(parts.tm_min),
		.second = static_cast<std::uint8_t>(parts.tm_sec),
		.millisecond = static_cast<std::uint16_t>(time.tv_nsec / NANOSECONDS_PER_MILLISECOND)};
}

} // namespace syslog::logger::detail

namespace syslog {

Logger::Logger(const netsockets::Socket socket, const Settings &settings)
	: socket_{socket}, app_name_{settings.app_name}, hostname_{settings.hostname}, facility_{settings.facility}
{
}

Logger::Logger(Logger &&other) noexcept
	: socket_{std::exchange(other.socket_, netsockets::Socket::NONE)}, app_name_{std::move(other.app_name_)},
	  hostname_{std::move(other.hostname_)}, facility_{other.facility_}
{
}

Logger &Logger::operator=(Logger &&other) noexcept
{
	if (this != &other) {
		if (socket_ != netsockets::Socket::NONE) {
			netsockets::close(socket_);
		}
		socket_ = std::exchange(other.socket_, netsockets::Socket::NONE);
		app_name_ = std::move(other.app_name_);
		hostname_ = std::move(other.hostname_);
		facility_ = other.facility_;
	}
	return *this;
}

Logger::~Logger()
{
	if (socket_ != netsockets::Socket::NONE) {
		netsockets::close(socket_);
	}
}

std::expected<Logger, OpenError> Logger::open(const Settings &settings)
{
	const auto socket = netsockets::open_client({.remote = settings.server, .local = {}});
	if (socket == netsockets::Socket::NONE) {
		return std::unexpected(OpenError::NO_SOCKET);
	}
	return Logger{socket, settings};
}

netsockets::SendResult Logger::log(const Severity severity, const std::string_view text) const
{
	const message::Header header{.facility = facility_, .severity = severity, .timestamp = logger::detail::now(),
		.hostname = hostname_, .app_name = app_name_, .process = static_cast<std::uint32_t>(getpid()),
		.message_id = {}};
	const auto room = netsockets::MAX_MESSAGE - message::format(header, {}, netsockets::MAX_MESSAGE).size();
	auto rest = text;
	do {
		const auto piece = rest.substr(0, message::piece_length(rest, room));
		rest.remove_prefix(piece.size());
		const auto formatted = message::format(header, piece, netsockets::MAX_MESSAGE);
		const auto result = netsockets::send(socket_, std::as_bytes(std::span{formatted}));
		if (result != netsockets::SendResult::SENT) {
			return result;
		}
	} while (!rest.empty());
	return netsockets::SendResult::SENT;
}

} // namespace syslog
