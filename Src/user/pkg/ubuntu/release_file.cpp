// Ubuntu's InRelease (see release_file.h); OpenPGP: RFC 9580
#include "release_file.h"
#include "archive_key.h"
#include "stanzas.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <memory>
#include <span>
#include <vector>

namespace pkg::ubuntu::detail {

constexpr std::string_view SIGNED_BEGIN = "-----BEGIN PGP SIGNED MESSAGE-----\n";
constexpr std::string_view SIGNATURE_BEGIN = "\n-----BEGIN PGP SIGNATURE-----\n";
constexpr std::string_view SIGNATURE_END = "-----END PGP SIGNATURE-----";

constexpr std::uint8_t SIGNATURE_PACKET = 2;
constexpr std::uint8_t VERSION = 4;
constexpr std::uint8_t TEXT_SIGNATURE = 1;
constexpr std::uint8_t RSA = 1;
constexpr std::uint8_t SHA512 = 10;
constexpr std::uint8_t ISSUER_KEY_ID = 16;
constexpr std::uint8_t ISSUER_FINGERPRINT = 33;

using Bytes = std::span<const std::uint8_t>;

std::uint64_t big_endian(const Bytes bytes)
{
	std::uint64_t value = 0;
	for (const auto byte : bytes) {
		value = value << 8 | byte;
	}
	return value;
}

std::vector<std::uint8_t> from_base64(const std::string_view text)
{
	constexpr std::string_view DIGITS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::vector<std::uint8_t> bytes;
	std::uint32_t bits = 0;
	int count = 0;
	for (const char c : text) {
		const auto digit = DIGITS.find(c);
		if (digit == std::string_view::npos) {
			continue;	// a line's end, padding
		}
		bits = bits << 6 | static_cast<std::uint32_t>(digit);
		count += 6;
		if (count >= 8) {
			count -= 8;
			bytes.push_back(static_cast<std::uint8_t>(bits >> count));
		}
	}
	return bytes;
}

// Length octets as packets and subpackets have them (one, two or five),
// taken off the front of bytes; nullopt if cut short or a partial length
std::optional<std::size_t> take_length(Bytes &bytes)
{
	if (bytes.empty()) {
		return std::nullopt;
	}
	const auto first = bytes[0];
	if (first < 192) {
		bytes = bytes.subspan(1);
		return first;
	}
	if (first < 224 && bytes.size() >= 2) {
		const std::size_t length = ((first - 192u) << 8) + bytes[1] + 192;
		bytes = bytes.subspan(2);
		return length;
	}
	if (first == 255 && bytes.size() >= 5) {
		const auto length = big_endian(bytes.subspan(1, 4));
		bytes = bytes.subspan(5);
		return length;
	}
	return std::nullopt;
}

// The body of the packet at the front of bytes, taken off; its kind in kind
std::optional<Bytes> take_packet(Bytes &bytes, std::uint8_t &kind)
{
	const auto header = bytes[0];
	bytes = bytes.subspan(1);
	std::optional<std::size_t> length;
	if ((header & 0x40) != 0) {
		kind = header & 0x3F;
		length = take_length(bytes);
	} else {
		kind = header >> 2 & 0xF;
		const std::size_t octets = std::size_t{1} << (header & 3);
		if (octets <= 4 && bytes.size() >= octets) {
			length = big_endian(bytes.first(octets));
			bytes = bytes.subspan(octets);
		}
	}
	if ((header & 0x80) == 0 || !length || *length > bytes.size()) {
		return std::nullopt;
	}
	const auto body = bytes.first(*length);
	bytes = bytes.subspan(*length);
	return body;
}

bool names_archive_key(Bytes subpackets)
{
	while (!subpackets.empty()) {
		const auto length = take_length(subpackets);
		if (!length || *length == 0 || *length > subpackets.size()) {
			return false;
		}
		const auto body = subpackets.first(*length);
		subpackets = subpackets.subspan(*length);
		const auto kind = body[0] & 0x7F;
		// the key id is a fingerprint's last 8 bytes
		if ((kind == ISSUER_KEY_ID && body.size() == 9) || (kind == ISSUER_FINGERPRINT && body.size() == 22)) {
			if (big_endian(body.last(8)) == archive_key::KEY_ID) {
				return true;
			}
		}
	}
	return false;
}

// A signature packet by Ubuntu's archive key
struct Signature {
	std::vector<std::uint8_t> hashed;	// its part the signature covers, with the trailer
	std::vector<std::uint8_t> value;	// of the modulus's length
};

std::optional<Signature> signature_in(const Bytes body)
{
	constexpr std::size_t FIXED = 6;	// version, type, key and hash algorithm, the hashed subpackets' length
	if (body.size() < FIXED || body[0] != VERSION || body[1] != TEXT_SIGNATURE || body[2] != RSA || body[3] != SHA512) {
		return std::nullopt;
	}
	const auto hashed_length = big_endian(body.subspan(4, 2));
	if (body.size() < FIXED + hashed_length + 2) {
		return std::nullopt;
	}
	const auto covered = body.first(FIXED + hashed_length);
	auto rest = body.subspan(covered.size());
	const auto unhashed_length = big_endian(rest.first(2));
	rest = rest.subspan(2);
	if (rest.size() < unhashed_length + 4) {
		return std::nullopt;
	}
	if (!names_archive_key(covered.subspan(FIXED)) && !names_archive_key(rest.first(unhashed_length))) {
		return std::nullopt;
	}
	rest = rest.subspan(unhashed_length + 2);	// and the digest's first two bytes
	const auto value_bytes = (big_endian(rest.first(2)) + 7) / 8;
	const auto modulus_bytes = archive_key::MODULUS.size() / 2;
	if (rest.size() < 2 + value_bytes || value_bytes > modulus_bytes) {
		return std::nullopt;
	}
	Signature signature{.hashed = {covered.begin(), covered.end()}, .value = std::vector<std::uint8_t>(modulus_bytes)};
	signature.hashed.push_back(VERSION);
	signature.hashed.push_back(0xFF);
	for (int shift = 24; shift >= 0; shift -= 8) {
		signature.hashed.push_back(static_cast<std::uint8_t>(covered.size() >> shift));
	}
	std::ranges::copy(rest.subspan(2, value_bytes), signature.value.end() - static_cast<std::ptrdiff_t>(value_bytes));
	return signature;
}

template <auto FREE>
struct Free {
	template <typename Thing>
	void operator()(Thing *thing) const { FREE(thing); }
};
template <typename Thing, auto FREE>
using Owned = std::unique_ptr<Thing, Free<FREE>>;
using Key = Owned<EVP_PKEY, EVP_PKEY_free>;

Key ubuntus_key()
{
	const std::string digits{archive_key::MODULUS};
	BIGNUM *number = nullptr;
	if (BN_hex2bn(&number, digits.c_str()) == 0) {
		return {};
	}
	const Owned<BIGNUM, BN_free> modulus{number};
	const Owned<OSSL_PARAM_BLD, OSSL_PARAM_BLD_free> builder{OSSL_PARAM_BLD_new()};
	if (!builder || OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_N, modulus.get()) != 1
		|| OSSL_PARAM_BLD_push_uint(builder.get(), OSSL_PKEY_PARAM_RSA_E, archive_key::EXPONENT) != 1) {
		return {};
	}
	const Owned<OSSL_PARAM, OSSL_PARAM_free> parameters{OSSL_PARAM_BLD_to_param(builder.get())};
	const Owned<EVP_PKEY_CTX, EVP_PKEY_CTX_free> context{EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr)};
	EVP_PKEY *key = nullptr;
	if (!parameters || !context || EVP_PKEY_fromdata_init(context.get()) != 1
		|| EVP_PKEY_fromdata(context.get(), &key, EVP_PKEY_PUBLIC_KEY, parameters.get()) != 1) {
		return {};
	}
	return Key{key};
}

bool is_right(const Signature &signature, const std::string_view text)
{
	const auto key = ubuntus_key();
	const Owned<EVP_MD_CTX, EVP_MD_CTX_free> context{EVP_MD_CTX_new()};
	return key && context && EVP_DigestVerifyInit(context.get(), nullptr, EVP_sha512(), nullptr, key.get()) == 1
		&& EVP_DigestVerifyUpdate(context.get(), text.data(), text.size()) == 1
		&& EVP_DigestVerifyUpdate(context.get(), signature.hashed.data(), signature.hashed.size()) == 1
		&& EVP_DigestVerifyFinal(context.get(), signature.value.data(), signature.value.size()) == 1;
}

// The clear-signed text's lines as signed: "- " taken off, no blanks at
// their ends, line_end between them
std::string lines_of(const std::string_view text, const std::string_view line_end)
{
	std::string lines;
	lines.reserve(text.size() + text.size() / 16);
	for (std::size_t at = 0; at <= text.size();) {
		const auto end = std::min(text.find('\n', at), text.size());
		auto line = text.substr(at, end - at);
		if (line.starts_with("- ")) {
			line.remove_prefix(2);
		}
		while (line.ends_with(' ') || line.ends_with('\t') || line.ends_with('\r')) {
			line.remove_suffix(1);
		}
		if (at != 0) {
			lines += line_end;
		}
		lines += line;
		at = end + 1;
	}
	return lines;
}

template <typename Number>
bool take_number(std::string_view &text, Number &number)
{
	text.remove_prefix(std::min(text.find_first_not_of(" :"), text.size()));
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	text.remove_prefix(static_cast<std::size_t>(end - text.data()));
	return error == std::errc{};
}

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

ReleaseFile::ReleaseFile(std::string text)
	: text_{std::move(text)}
{
}

std::expected<ReleaseFile, std::string> ReleaseFile::verified(const std::string_view in_release)
{
	const auto headers_end = in_release.find("\n\n");
	const auto signature_at = in_release.rfind(detail::SIGNATURE_BEGIN);
	const auto signature_end = in_release.rfind(detail::SIGNATURE_END);
	if (!in_release.starts_with(detail::SIGNED_BEGIN) || headers_end == std::string_view::npos
		|| signature_at == std::string_view::npos || signature_at < headers_end + 2 || signature_end == std::string_view::npos
		|| signature_end < signature_at) {
		return std::unexpected("not a signed release file");
	}
	const auto text = in_release.substr(headers_end + 2, signature_at - headers_end - 2);
	auto armor = in_release.substr(signature_at + detail::SIGNATURE_BEGIN.size(),
		signature_end - signature_at - detail::SIGNATURE_BEGIN.size());
	const auto armor_headers_end = armor.starts_with('\n') ? 0 : armor.find("\n\n");
	armor.remove_prefix(std::min(armor_headers_end, armor.size()));
	armor = armor.substr(0, armor.rfind("\n="));	// its checksum
	const auto packets = detail::from_base64(armor);
	const auto as_signed = detail::lines_of(text, "\r\n");
	for (detail::Bytes rest{packets}; !rest.empty();) {
		std::uint8_t kind = 0;
		const auto body = detail::take_packet(rest, kind);
		if (!body) {
			break;
		}
		if (kind != detail::SIGNATURE_PACKET) {
			continue;
		}
		const auto signature = detail::signature_in(*body);
		if (signature && detail::is_right(*signature, as_signed)) {
			return ReleaseFile{detail::lines_of(text, "\n")};
		}
	}
	return std::unexpected("not signed by Ubuntu's archive key");
}

std::string_view ReleaseFile::suite() const
{
	return field(text_, "Suite");
}

std::optional<std::int64_t> ReleaseFile::made_at() const
{
	constexpr std::array<std::string_view, 12> MONTHS = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
		"Nov", "Dec"};
	auto date = field(text_, "Date");	// "Wed, 30 Dec 2026  3:35:31 UTC"
	date.remove_prefix(std::min(date.find(' '), date.size()));
	unsigned day = 0;
	int year = 0;
	int hours = 0;
	int minutes = 0;
	int seconds = 0;
	if (!detail::take_number(date, day) || date.size() < 5) {
		return std::nullopt;
	}
	const auto month = std::ranges::find(MONTHS, date.substr(1, 3));
	date.remove_prefix(4);
	if (month == MONTHS.end() || !detail::take_number(date, year) || !detail::take_number(date, hours)
		|| !detail::take_number(date, minutes) || !detail::take_number(date, seconds)) {
		return std::nullopt;
	}
	const std::chrono::sys_days days = std::chrono::year_month_day{std::chrono::year{year},
		std::chrono::month{static_cast<unsigned>(month - MONTHS.begin()) + 1}, std::chrono::day{day}};
	return days.time_since_epoch().count() * std::int64_t{86400} + hours * 3600 + minutes * 60 + seconds;
}

std::optional<ListedFile> ReleaseFile::file(const std::string_view path) const
{
	const auto files = field(text_, "SHA256");
	for (std::size_t at = 0; at < files.size();) {
		const auto end = std::min(files.find('\n', at), files.size());
		auto line = files.substr(at, end - at);	// " HASH   SIZE PATH"
		at = end + 1;
		if (!line.ends_with(path) || !line.substr(0, line.size() - path.size()).ends_with(' ')) {
			continue;
		}
		line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
		const auto hash = line.substr(0, line.find(' '));
		line.remove_prefix(hash.size());
		std::uint64_t size = 0;
		if (hash.size() == 64 && detail::take_number(line, size)) {
			return ListedFile{.size = size, .sha256 = std::string{hash}};
		}
	}
	return std::nullopt;
}

} // namespace pkg::ubuntu
