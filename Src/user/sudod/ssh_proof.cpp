#include "ssh_proof.h"

#include <cstddef>
#include <cstdint>

namespace sudod::ssh_proof::detail {

constexpr char USERAUTH_REQUEST = 50;
constexpr std::string_view SERVICE = "ssh-connection";
constexpr std::string_view METHOD = "publickey";
constexpr std::string_view METHOD_WITH_HOST = "publickey-hostbound-v00@openssh.com";	// the server's key follows

std::optional<std::string_view> take_string(std::string_view &rest)
{
	constexpr std::size_t LENGTH_BYTES = 4;	// most significant first
	if (rest.size() < LENGTH_BYTES) {
		return std::nullopt;
	}
	std::uint32_t size = 0;
	for (std::size_t i = 0; i < LENGTH_BYTES; ++i) {
		size = size << 8 | static_cast<unsigned char>(rest[i]);
	}
	rest.remove_prefix(LENGTH_BYTES);
	if (size > rest.size()) {
		return std::nullopt;
	}
	const auto text = rest.substr(0, size);
	rest.remove_prefix(size);
	return text;
}

bool take_byte(std::string_view &rest, const char expected)
{
	if (!rest.starts_with(expected)) {
		return false;
	}
	rest.remove_prefix(1);
	return true;
}

} // namespace sudod::ssh_proof::detail

namespace sudod::ssh_proof {

std::optional<Proof> read(std::string_view signed_text)
{
	const auto connection = detail::take_string(signed_text);
	if (!connection || connection->empty() || !detail::take_byte(signed_text, detail::USERAUTH_REQUEST)) {
		return std::nullopt;
	}
	const auto name = detail::take_string(signed_text);
	const auto service = detail::take_string(signed_text);
	const auto method = detail::take_string(signed_text);
	if (!name || service != detail::SERVICE || (method != detail::METHOD && method != detail::METHOD_WITH_HOST)
		|| !detail::take_byte(signed_text, 1)) {
		return std::nullopt;
	}
	const auto algorithm = detail::take_string(signed_text);
	const auto key = detail::take_string(signed_text);
	if (!algorithm || !key || (method == detail::METHOD_WITH_HOST && !detail::take_string(signed_text)) || !signed_text.empty()) {
		return std::nullopt;
	}
	return Proof{std::string{*connection}, std::string{*name}, std::string{*key}};
}

} // namespace sudod::ssh_proof
