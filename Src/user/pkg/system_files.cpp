// A package's system files on the QOS volume, through sbin/update (see system_files.h)
#include "system_files.h"
#include "files.h"
#include "protocol.h"	// sbin/update's (Src/user/update)

#include "qos/modules/fs.h"

#include <span>

namespace pkg::system_files::detail {

constexpr std::size_t PIECE = 4096;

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
		if (sent == 0 || sent == fs::NO_SIZE) {
			return false;
		}
		bytes.remove_prefix(sent);
	}
	return true;
}

// The daemon's answer line, until it closes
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
		if (got == 0 || got == fs::NO_SIZE) {
			break;
		}
		answer.append(buffer, got);
	}
	while (!answer.empty() && answer.back() == '\n') {
		answer.pop_back();
	}
	return answer;
}

// One request with its parts sent, the answer if it starts with success
std::expected<std::string, std::string> ask(const std::string_view target, const std::string &header, const SignedManifest &manifest,
	const std::string_view file, const std::string_view success)
{
	sockets::Stream stream{};
	if (fs::open_socket(update::protocol::SOCKET, stream) != 0) {
		return std::unexpected("/" + std::string{target} + ": no sbin/update daemon (on the local socket "
			+ std::string{update::protocol::SOCKET} + ")");
	}
	const bool is_sent = send_all(stream, header) && send_all(stream, manifest.text) && send_all(stream, manifest.signature)
		&& send_all(stream, file);
	const auto answer = is_sent ? answer_of(stream) : std::string{};
	static_cast<void>(fs::close_socket(stream));
	if (answer.starts_with(success)) {
		return answer;
	}
	return std::unexpected("/" + std::string{target} + ": sbin/update: " + (answer.empty() ? "no answer" : answer));
}

} // namespace pkg::system_files::detail

namespace pkg::system_files {

std::expected<Effect, std::string> install(const std::string_view target, const std::string_view source,
	const SignedManifest &manifest)
{
	const auto file = files::read_whole(source);
	if (!file) {
		return std::unexpected(std::string{source} + ": can't be read");
	}
	if (file->size() > update::protocol::MAX_FILE) {
		return std::unexpected("/" + std::string{target} + ": bigger than a file of the QOS volume can be");
	}
	const auto header = update::protocol::package_file_header(target, static_cast<std::uint32_t>(file->size()),
		static_cast<std::uint32_t>(manifest.text.size()), static_cast<std::uint32_t>(manifest.signature.size()));
	const auto answer = detail::ask(target, header, manifest, *file, update::protocol::INSTALLED);
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return answer->ends_with(update::protocol::AFTER_RESTART) ? Effect::AFTER_RESTART : Effect::NOW;
}

std::expected<void, std::string> remove(const std::string_view target, const SignedManifest &manifest)
{
	const auto header = update::protocol::package_remove_header(target, static_cast<std::uint32_t>(manifest.text.size()),
		static_cast<std::uint32_t>(manifest.signature.size()));
	const auto answer = detail::ask(target, header, manifest, {}, update::protocol::REMOVED);
	if (!answer) {
		return std::unexpected(answer.error());
	}
	return {};
}

} // namespace pkg::system_files
