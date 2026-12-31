// sbin/update's client (see client.h)
#include "client.h"
#include "protocol.h"

#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <cstdio>
#include <optional>
#include <span>
#include <string>

namespace update::client::detail {

constexpr std::size_t PIECE = 4096;

std::optional<std::string> read_file(const std::string &path)
{
	std::FILE *const file = std::fopen(path.c_str(), "rb");
	if (file == nullptr) {
		return std::nullopt;
	}
	std::string bytes;
	char buffer[PIECE];
	std::size_t got = 0;
	while ((got = std::fread(buffer, 1, sizeof(buffer), file)) != 0) {
		bytes.append(buffer, got);
	}
	const bool is_read = std::ferror(file) == 0;
	std::fclose(file);
	if (!is_read) {
		return std::nullopt;
	}
	return bytes;
}

void wait(const sockets::Stream stream, const std::uint32_t events)
{
	sockets::WaitFor things[1]{{sockets::Kind::STREAM, static_cast<std::uint32_t>(stream), events, 0}};
	static_cast<void>(fs::wait_sockets(things, sockets::NO_TIME_LIMIT));
}

bool send_all(const sockets::Stream stream, std::string_view bytes)
{
	while (!bytes.empty()) {
		const auto sent = fs::send(stream, std::as_bytes(std::span{bytes.data(), bytes.size()}));
		if (sent == fs::NOT_YET) {
			wait(stream, sockets::WRITABLE);
			continue;
		}
		if (sent == 0 || sent == fs::FAILED) {
			return false;
		}
		bytes.remove_prefix(sent);
	}
	return true;
}

// Everything the daemon says, until it closes
std::string answer_of(const sockets::Stream stream)
{
	std::string answer;
	char buffer[PIECE];
	for (;;) {
		const auto got = fs::receive(stream, std::as_writable_bytes(std::span{buffer}));
		if (got == fs::NOT_YET) {
			wait(stream, sockets::READABLE);
			continue;
		}
		if (got == 0 || got == fs::FAILED) {
			return answer;
		}
		answer.append(buffer, got);
	}
}

// header and file sent, the answer printed; 0 if it starts with done
int request(const std::string &header, const std::string_view file, const std::string_view done)
{
	auto &err = qos::runtime::stream::err();
	sockets::Stream stream{};
	if (fs::open_socket(protocol::SOCKET, stream) != 0) {
		qos::runtime::println(err, "update: no daemon on the local socket {} (sbin/update --daemon)", protocol::SOCKET);
		return 1;
	}
	const bool is_sent = send_all(stream, header)
		&& send_all(stream, file);
	auto answer = is_sent ? answer_of(stream) : std::string{};
	static_cast<void>(fs::close_socket(stream));
	while (!answer.empty() && answer.back() == '\n') {
		answer.pop_back();
	}
	if (answer.empty()) {
		qos::runtime::println(err, "update: the daemon gave no answer");
		return 1;
	}
	qos::runtime::println("update: {}", answer);
	return answer.starts_with(done) ? 0 : 1;
}

} // namespace update::client::detail

namespace update::client {

int install(const std::string_view path, const std::string_view target)
{
	auto &err = qos::runtime::stream::err();
	const auto file = detail::read_file(std::string{path});
	if (!file) {
		qos::runtime::println(err, "update: can't read {}", path);
		return 1;
	}
	if (file->size() > protocol::MAX_FILE) {
		qos::runtime::println(err, "update: {} is too big", path);
		return 1;
	}
	return detail::request(protocol::request_header(target, static_cast<std::uint32_t>(file->size())), *file, protocol::INSTALLED);
}

int remove(const std::string_view target)
{
	return detail::request(protocol::remove_header(target), {}, protocol::REMOVED);
}

} // namespace update::client
