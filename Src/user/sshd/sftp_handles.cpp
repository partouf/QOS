#include "sftp_handles.h"

#include <libssh/sftpserver.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string_view>

namespace sshd::sftp_handles::detail {

// An SFTP packet (version 3): its length, its type, the request's id, then
// what the type has; strings as a length and that many bytes
constexpr std::size_t LENGTH_BYTES = 4;
constexpr std::size_t TYPE_AT = LENGTH_BYTES;
constexpr std::size_t ID_AT = TYPE_AT + 1;
constexpr std::size_t FIRST_STRING_AT = ID_AT + 4;

std::uint32_t number_at(const std::span<const std::uint8_t> bytes, const std::size_t at)
{
	return std::uint32_t{bytes[at]} << 24 | std::uint32_t{bytes[at + 1]} << 16 | std::uint32_t{bytes[at + 2]} << 8
		| bytes[at + 3];
}

void put_number(std::vector<std::uint8_t> &bytes, const std::uint32_t number)
{
	bytes.insert(bytes.end(), {static_cast<std::uint8_t>(number >> 24), static_cast<std::uint8_t>(number >> 16),
		static_cast<std::uint8_t>(number >> 8), static_cast<std::uint8_t>(number)});
}

// The packet's first string (OPEN's path, CLOSE's and FSETSTAT's handle);
// nothing if the packet is too short for it
std::optional<std::span<const std::uint8_t>> first_string(const std::span<const std::uint8_t> packet)
{
	if (packet.size() < FIRST_STRING_AT + LENGTH_BYTES) {
		return std::nullopt;
	}
	const std::uint32_t length = number_at(packet, FIRST_STRING_AT);
	if (length > packet.size() - FIRST_STRING_AT - LENGTH_BYTES) {
		return std::nullopt;
	}
	return packet.subspan(FIRST_STRING_AT + LENGTH_BYTES, length);
}

// libssh's record of handle; nullptr if it has none
const void *record_of(const sftp_session sftp, const std::span<const std::uint8_t> handle)
{
	ssh_string text = ssh_string_new(handle.size());
	if (text == nullptr) {
		return nullptr;
	}
	ssh_string_fill(text, handle.data(), handle.size());
	const void *record = sftp_handle(sftp, text);
	ssh_string_free(text);
	return record;
}

// libssh's handles are the indices of its records (native byte order), a
// new one the first free index
std::vector<std::uint8_t> handle_of(const std::uint32_t index)
{
	std::vector<std::uint8_t> handle(sizeof index);
	std::memcpy(handle.data(), &index, sizeof index);
	return handle;
}

std::uint32_t first_free_index(const sftp_session sftp)
{
	std::uint32_t index = 0;
	while (record_of(sftp, handle_of(index)) != nullptr) {
		++index;
	}
	return index;
}

// The SETSTAT packet for an FSETSTAT on handle (the packet's first
// string) of the file at path: the same id and attributes
std::vector<std::uint8_t> setstat_of(const std::span<const std::uint8_t> fsetstat,
	const std::span<const std::uint8_t> handle, const std::string_view path)
{
	const auto attributes = fsetstat.subspan(FIRST_STRING_AT + LENGTH_BYTES + handle.size());
	std::vector<std::uint8_t> packet;
	put_number(packet, 0);
	packet.push_back(SSH_FXP_SETSTAT);
	packet.insert(packet.end(), fsetstat.begin() + ID_AT, fsetstat.begin() + FIRST_STRING_AT);
	put_number(packet, static_cast<std::uint32_t>(path.size()));
	packet.insert(packet.end(), path.begin(), path.end());
	packet.insert(packet.end(), attributes.begin(), attributes.end());
	const auto length = static_cast<std::uint32_t>(packet.size() - LENGTH_BYTES);
	for (std::size_t at = 0; at < LENGTH_BYTES; ++at) {
		packet[at] = static_cast<std::uint8_t>(length >> (8 * (LENGTH_BYTES - 1 - at)));
	}
	return packet;
}

} // namespace sshd::sftp_handles::detail

namespace sshd::sftp_handles {

int OpenedFiles::serve(const ssh_session session, const ssh_channel channel, const std::span<std::uint8_t> packet,
	sftp_session &sftp)
{
	const auto pass = [&](const std::span<std::uint8_t> bytes) {
		return sftp_channel_default_data_callback(session, channel, bytes.data(),
			static_cast<std::uint32_t>(bytes.size()), 0, &sftp);
	};
	const auto string = detail::first_string(packet);
	if (!string || sftp == nullptr) {
		return pass(packet);
	}
	const std::uint8_t type = packet[detail::TYPE_AT];
	if (type == SSH_FXP_FSETSTAT) {
		const void *record = detail::record_of(sftp, *string);
		const auto file = std::ranges::find(files_, record, &OpenedFile::record);
		if (record == nullptr || file == files_.end()) {
			return pass(packet);	// libssh answers "unsupported"
		}
		auto setstat = detail::setstat_of(packet, *string, file->path);
		const int result = pass(setstat);
		return result < 0 ? result : static_cast<int>(packet.size());
	}
	if (type == SSH_FXP_CLOSE) {
		const void *record = detail::record_of(sftp, *string);
		std::erase_if(files_, [&](const OpenedFile &file) { return file.record == record; });
		return pass(packet);
	}
	if (type == SSH_FXP_OPEN) {
		const auto index = detail::first_free_index(sftp);
		const int result = pass(packet);
		if (const void *record = detail::record_of(sftp, detail::handle_of(index)); result >= 0 && record != nullptr) {
			files_.push_back({record, std::string{string->begin(), string->end()}});
		}
		return result;
	}
	return pass(packet);
}

} // namespace sshd::sftp_handles
