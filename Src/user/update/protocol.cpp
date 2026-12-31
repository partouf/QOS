// sbin/update's requests (see protocol.h)
#include "protocol.h"

#include <charconv>
#include <vector>

namespace update::protocol::detail {

std::optional<std::uint32_t> number_of(const std::string_view text, const std::uint32_t most)
{
	std::uint32_t number = 0;
	const auto [stop, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	if (text.empty() || error != std::errc{} || stop != text.data() + text.size() || number > most) {
		return std::nullopt;
	}
	return number;
}

std::vector<std::string_view> words_of(std::string_view line)
{
	std::vector<std::string_view> words;
	while (!line.empty()) {
		const auto space = line.find(' ');
		words.push_back(line.substr(0, space));
		line = space == std::string_view::npos ? std::string_view{} : line.substr(space + 1);
	}
	return words;
}

} // namespace update::protocol::detail

namespace update::protocol {

std::string request_header(const std::string_view target, const std::uint32_t size)
{
	return "install " + std::string{target} + " " + std::to_string(size) + "\n";
}

std::string remove_header(const std::string_view target)
{
	return "remove " + std::string{target} + "\n";
}

std::string package_file_header(const std::string_view target, const std::uint32_t size, const std::uint32_t manifest_size,
	const std::uint32_t signature_size)
{
	return "package-file " + std::string{target} + " " + std::to_string(size) + " " + std::to_string(manifest_size) + " "
		+ std::to_string(signature_size) + "\n";
}

std::string package_remove_header(const std::string_view target, const std::uint32_t manifest_size,
	const std::uint32_t signature_size)
{
	return "package-remove " + std::string{target} + " " + std::to_string(manifest_size) + " "
		+ std::to_string(signature_size) + "\n";
}

std::uint64_t Header::body_size() const
{
	return std::uint64_t{size} + manifest_size + signature_size;
}

std::optional<Header> header_of(const std::string_view received, bool &is_bad)
{
	is_bad = false;
	const auto end = received.find('\n');
	if (end == std::string_view::npos) {
		is_bad = received.size() > 256;	// no line is that long: not a request
		return std::nullopt;
	}
	is_bad = true;
	const auto words = detail::words_of(received.substr(0, end));
	if (words.size() < 2 || words[1].empty()) {
		return std::nullopt;
	}
	Header header{.kind = Kind::INSTALL, .target = std::string{words[1]}, .length = end + 1};
	if (words[0] == "install" && words.size() == 3) {
		const auto size = detail::number_of(words[2], MAX_FILE);
		if (!size) {
			return std::nullopt;
		}
		header.size = *size;
	} else if (words[0] == "package-file" && words.size() == 5) {
		const auto size = detail::number_of(words[2], MAX_FILE);
		const auto manifest = detail::number_of(words[3], MAX_MANIFEST);
		const auto signature = detail::number_of(words[4], MAX_SIGNATURE);
		if (!size || !manifest || !signature) {
			return std::nullopt;
		}
		header = {.kind = Kind::PACKAGE_FILE, .target = std::move(header.target), .size = *size, .manifest_size = *manifest,
			.signature_size = *signature, .length = header.length};
	} else if (words[0] == "package-remove" && words.size() == 4) {
		const auto manifest = detail::number_of(words[2], MAX_MANIFEST);
		const auto signature = detail::number_of(words[3], MAX_SIGNATURE);
		if (!manifest || !signature) {
			return std::nullopt;
		}
		header = {.kind = Kind::PACKAGE_REMOVE, .target = std::move(header.target), .manifest_size = *manifest,
			.signature_size = *signature, .length = header.length};
	} else if (words[0] == "remove" && words.size() == 2) {
		header.kind = Kind::REMOVE;
	} else {
		return std::nullopt;
	}
	is_bad = false;
	return header;
}

} // namespace update::protocol
