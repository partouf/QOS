#include "protocol.h"

#include <cstddef>
#include <utility>

namespace sudo::protocol::detail {

constexpr std::size_t HEADER = 5;	// kind and length
constexpr std::string_view SIGNED_PREFIX{"qos-sudo request\0", 17};

void append_number(std::string &out, const std::uint32_t number)
{
	for (std::uint32_t shift = 0; shift < 32; shift += 8) {
		out += static_cast<char>((number >> shift) & 0xFF);
	}
}

std::uint32_t number_at(const std::string_view bytes)
{
	std::uint32_t number = 0;
	for (std::size_t i = 0; i < 4; ++i) {
		number |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
	}
	return number;
}

} // namespace sudo::protocol::detail

namespace sudo::protocol {

std::string frame(const Kind kind, const std::string_view payload)
{
	std::string out;
	out.reserve(detail::HEADER + payload.size());
	out += static_cast<char>(kind);
	detail::append_number(out, static_cast<std::uint32_t>(payload.size()));
	out += payload;
	return out;
}

std::optional<Frame> take_frame(std::string &received, const std::uint32_t most_bytes, bool &is_too_big)
{
	is_too_big = false;
	if (received.size() < detail::HEADER) {
		return std::nullopt;
	}
	const auto length = detail::number_at(std::string_view{received}.substr(1));
	if (length > most_bytes) {
		is_too_big = true;
		return std::nullopt;
	}
	if (received.size() < detail::HEADER + length) {
		return std::nullopt;
	}
	Frame taken{static_cast<Kind>(received[0]), received.substr(detail::HEADER, length)};
	received.erase(0, detail::HEADER + length);
	return taken;
}

std::string encode(const Request &request)
{
	std::string out;
	out += static_cast<char>(request.clearance);
	out += request.directory;
	out += '\0';
	return out + encode_words(request.command);	// a program's arguments: none holds a '\0'
}

std::string encode_words(const std::vector<std::string> &words)
{
	std::string out;
	for (const auto &word : words) {
		out += word;
		out += '\0';
	}
	return out;
}

std::optional<std::vector<std::string>> decode_words(std::string_view payload)
{
	std::vector<std::string> words;
	while (!payload.empty()) {
		const auto end = payload.find('\0');
		if (end == std::string_view::npos) {
			return std::nullopt;	// every word ends with one
		}
		words.emplace_back(payload.substr(0, end));
		payload.remove_prefix(end + 1);
	}
	return words;
}

std::optional<Request> decode(const std::string_view payload)
{
	if (payload.empty()) {
		return std::nullopt;
	}
	const auto end = payload.find('\0', 1);
	if (end == std::string_view::npos) {
		return std::nullopt;
	}
	auto words = decode_words(payload.substr(end + 1));
	if (!words || words->empty() || words->front().empty()) {
		return std::nullopt;
	}
	return Request{static_cast<std::uint8_t>(payload[0]), std::string{payload.substr(1, end - 1)}, std::move(*words)};
}

std::string signed_text(const std::string_view challenge, const std::string_view request_payload)
{
	std::string text{detail::SIGNED_PREFIX};
	text += challenge;
	text += request_payload;
	return text;
}

std::string encode_number(const std::uint32_t number)
{
	std::string out;
	detail::append_number(out, number);
	return out;
}

std::optional<std::uint32_t> decode_number(const std::string_view payload)
{
	if (payload.size() != 4) {
		return std::nullopt;
	}
	return detail::number_at(payload);
}

} // namespace sudo::protocol
