/* NetSurf on QOS: the WHATWG URL Standard's parsing (dukky_url_parser.h).
 * CTRE's patterns (one struct of them, below) take the input apart and
 * recognise its tokens; the code around them does what the standard's
 * states do with the parts: percent-encoding, paths' "." and "..", the
 * base URL's parts, hosts (IPv4, IPv6, domains, opaque), and the setters'
 * state overrides. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */
#include "dukky_url_parser.h"

#include <ctre.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace url {

namespace detail {

struct Patterns {
	static constexpr auto scheme = ctre::starts_with<R"re(([A-Za-z][A-Za-z0-9+.\-]*):)re">;
	static constexpr auto pathQueryFragment = ctre::match<R"re(([^?#]*)(?:\?([^#]*))?(?:#([\s\S]*))?)re">;
	static constexpr auto queryFragment = ctre::match<R"re(([^#]*)(?:#([\s\S]*))?)re">;
	static constexpr auto authorityEnd = ctre::search<R"re([/?#])re">;
	static constexpr auto authorityEndSpecial = ctre::search<R"re([/\\?#])re">;
	/* the last '@' ends the credentials */
	static constexpr auto credentialsHost = ctre::match<R"re((?:([\s\S]*)@)?([\s\S]*))re">;
	static constexpr auto usernamePassword = ctre::match<R"re(([^:]*)(?::([\s\S]*))?)re">;
	/* a ':' outside brackets starts the port */
	static constexpr auto hostPort = ctre::match<R"re(((?:[^:\[]|\[[^\]]*(?:\]|$))*)(?::([\s\S]*))?)re">;
	static constexpr auto digits = ctre::match<R"re([0-9]*)re">;
	static constexpr auto leadingDigits = ctre::starts_with<R"re([0-9]*)re">;
	static constexpr auto leadingSlashes = ctre::starts_with<R"re([/\\]*)re">;
	static constexpr auto ipv4Hex = ctre::match<R"re(0[xX]([0-9A-Fa-f]*))re">;
	static constexpr auto ipv4Octal = ctre::match<R"re(0([0-7]*))re">;
	static constexpr auto ipv4Decimal = ctre::match<R"re([0-9]+)re">;
	static constexpr auto ipv6Piece = ctre::match<R"re([0-9A-Fa-f]{1,4})re">;
	static constexpr auto ipv6Ipv4 =
		ctre::match<R"re((0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2}))re">;
	static constexpr auto windowsDriveLetter = ctre::match<R"re([A-Za-z][:|])re">;
	static constexpr auto normalizedWindowsDriveLetter = ctre::match<R"re([A-Za-z]:)re">;
	static constexpr auto startsWithWindowsDriveLetter = ctre::match<R"re([A-Za-z][:|](?:[/\\?#][\s\S]*)?)re">;
	static constexpr auto singleDot = ctre::match<R"re(\.|%2[eE])re">;
	static constexpr auto doubleDot = ctre::match<R"re((?:\.|%2[eE]){2})re">;
	static constexpr auto segmentsSpecial = ctre::split<R"re([/\\])re">;
	static constexpr auto segments = ctre::split<R"re(/)re">;
	static constexpr auto forbiddenHost = ctre::search<R"re([\x00\x09\x0A\x0D #/:<>?@\[\\\]^|])re">;
	static constexpr auto forbiddenDomain =
		ctre::search<R"re([\x00-\x20#%/:<>?@\[\\\]^|\x7F])re">;
	static constexpr auto formPairs = ctre::split<R"re(&)re">;
	static constexpr auto formPair = ctre::match<R"re(([^=]*)(?:=([\s\S]*))?)re">;
	static constexpr auto punycodeLabel = ctre::match<R"re([xX][nN]--([\s\S]*))re">;
};

/* Where text's authority (or host) ends: at a '/', '?' or '#', and a '\'
 * for special schemes */
static size_t authority_end(std::string_view text, bool special)
{
	if (special) {
		if (auto m = Patterns::authorityEndSpecial(text)) {
			return static_cast<size_t>(m.to_view().data() - text.data());
		}
	} else if (auto m = Patterns::authorityEnd(text)) {
		return static_cast<size_t>(m.to_view().data() - text.data());
	}
	return text.size();
}

/* A capture as a view */
template <typename Capture>
static std::string_view view(const Capture &capture)
{
	return capture.to_view();
}

static std::optional<int> default_port(std::string_view scheme)
{
	if (scheme == "http" || scheme == "ws") {
		return 80;
	}
	if (scheme == "https" || scheme == "wss") {
		return 443;
	}
	if (scheme == "ftp") {
		return 21;
	}
	return std::nullopt;
}

static std::string lower_ascii(std::string_view text)
{
	std::string result(text);
	for (char &c : result) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	return result;
}

/* Leading and trailing C0 controls and spaces go, and every tab and
 * newline */
static std::string remove_tabs_and_newlines(std::string_view input)
{
	std::string result;
	result.reserve(input.size());
	for (char c : input) {
		if (c != '\t' && c != '\n' && c != '\r') {
			result.push_back(c);
		}
	}
	return result;
}

static std::string_view trim_c0_and_spaces(std::string_view input)
{
	while (!input.empty() && static_cast<unsigned char>(input.front()) <= 0x20) {
		input.remove_prefix(1);
	}
	while (!input.empty() && static_cast<unsigned char>(input.back()) <= 0x20) {
		input.remove_suffix(1);
	}
	return input;
}

static bool is_in_set(unsigned char c, EncodeSet set)
{
	if (c < 0x20 || c > 0x7E) {
		return true;
	}
	auto is_one_of = [c](const char *chars) {
		for (; *chars != '\0'; chars++) {
			if (static_cast<unsigned char>(*chars) == c) {
				return true;
			}
		}
		return false;
	};
	switch (set) {
	case EncodeSet::C0_CONTROL:
		return false;
	case EncodeSet::FRAGMENT:
		return is_one_of(" \"<>`");
	case EncodeSet::QUERY:
		return is_one_of(" \"#<>");
	case EncodeSet::SPECIAL_QUERY:
		return is_one_of(" \"#<>'");
	case EncodeSet::PATH:
		return is_one_of(" \"#<>?^`{}");
	case EncodeSet::USERINFO:
		return is_one_of(" \"#<>?^`{}/:;=@[\\]|");
	case EncodeSet::COMPONENT:
		return is_one_of(" \"#<>?^`{}/:;=@[\\]|$%&+,");
	case EncodeSet::FORM:
		return is_one_of(" \"#<>?^`{}/:;=@[\\]|$%&+,!'()~");
	}
	return true;
}

static int hex_value(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

/* UTF-8 (QuickJS's lone surrogates, ED A0..BF xx, included) to code
 * points, the Encoding Standard's way: an invalid sequence is U+FFFD */
static std::vector<uint32_t> code_points(std::string_view text)
{
	std::vector<uint32_t> result;
	size_t at = 0;
	while (at < text.size()) {
		auto byte = static_cast<unsigned char>(text[at]);
		if (byte < 0x80) {
			result.push_back(byte);
			at++;
			continue;
		}
		if (byte == 0xED && at + 2 < text.size() && static_cast<unsigned char>(text[at + 1]) >= 0xA0 &&
				static_cast<unsigned char>(text[at + 1]) <= 0xBF) {
			result.push_back(0xFFFD);	/* a lone surrogate */
			at += 3;
			continue;
		}
		int needed = 0;
		uint32_t code = 0;
		unsigned char lower = 0x80;
		unsigned char upper = 0xBF;
		if (byte >= 0xC2 && byte <= 0xDF) {
			needed = 1;
			code = byte & 0x1F;
		} else if (byte >= 0xE0 && byte <= 0xEF) {
			lower = byte == 0xE0 ? 0xA0 : 0x80;
			upper = byte == 0xED ? 0x9F : 0xBF;
			needed = 2;
			code = byte & 0x0F;
		} else if (byte >= 0xF0 && byte <= 0xF4) {
			lower = byte == 0xF0 ? 0x90 : 0x80;
			upper = byte == 0xF4 ? 0x8F : 0xBF;
			needed = 3;
			code = byte & 0x07;
		} else {
			result.push_back(0xFFFD);
			at++;
			continue;
		}
		at++;
		int seen = 0;
		while (seen < needed) {
			if (at >= text.size()) {
				break;
			}
			auto next = static_cast<unsigned char>(text[at]);
			if (next < lower || next > upper) {
				break;
			}
			lower = 0x80;
			upper = 0xBF;
			code = (code << 6) | (next & 0x3F);
			at++;
			seen++;
		}
		result.push_back(seen == needed ? code : 0xFFFD);
	}
	return result;
}

static void append_utf8(std::string &out, uint32_t code)
{
	if (code < 0x80) {
		out.push_back(static_cast<char>(code));
	} else if (code < 0x800) {
		out.push_back(static_cast<char>(0xC0 | (code >> 6)));
		out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
	} else if (code < 0x10000) {
		out.push_back(static_cast<char>(0xE0 | (code >> 12)));
		out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
	} else {
		out.push_back(static_cast<char>(0xF0 | (code >> 18)));
		out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
		out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
	}
}

/* -- Punycode (RFC 3492) ---------------------------------------------------- */

constexpr uint32_t PUNY_BASE = 36;
constexpr uint32_t PUNY_TMIN = 1;
constexpr uint32_t PUNY_TMAX = 26;
constexpr uint32_t PUNY_SKEW = 38;
constexpr uint32_t PUNY_DAMP = 700;
constexpr uint32_t PUNY_INITIAL_BIAS = 72;
constexpr uint32_t PUNY_INITIAL_N = 128;

static uint32_t puny_adapt(uint32_t delta, uint32_t points, bool is_first)
{
	delta = is_first ? delta / PUNY_DAMP : delta / 2;
	delta += delta / points;
	uint32_t k = 0;
	while (delta > ((PUNY_BASE - PUNY_TMIN) * PUNY_TMAX) / 2) {
		delta /= PUNY_BASE - PUNY_TMIN;
		k += PUNY_BASE;
	}
	return k + (PUNY_BASE - PUNY_TMIN + 1) * delta / (delta + PUNY_SKEW);
}

static char puny_digit(uint32_t d)
{
	return static_cast<char>(d < 26 ? 'a' + d : '0' + (d - 26));
}

static uint32_t puny_threshold(uint32_t k, uint32_t bias)
{
	return k <= bias ? PUNY_TMIN : k >= bias + PUNY_TMAX ? PUNY_TMAX : k - bias;
}

static std::optional<std::string> punycode_encode(const std::vector<uint32_t> &input)
{
	std::string output;
	for (uint32_t c : input) {
		if (c < 0x80) {
			output.push_back(static_cast<char>(c));
		}
	}
	uint32_t basic = static_cast<uint32_t>(output.size());
	uint32_t handled = basic;
	if (basic > 0) {
		output.push_back('-');
	}
	uint32_t n = PUNY_INITIAL_N;
	uint64_t delta = 0;
	uint32_t bias = PUNY_INITIAL_BIAS;
	while (handled < input.size()) {
		uint32_t m = UINT32_MAX;
		for (uint32_t c : input) {
			if (c >= n && c < m) {
				m = c;
			}
		}
		delta += static_cast<uint64_t>(m - n) * (handled + 1);
		if (delta > UINT32_MAX) {
			return std::nullopt;
		}
		n = m;
		for (uint32_t c : input) {
			if (c < n && ++delta > UINT32_MAX) {
				return std::nullopt;
			}
			if (c == n) {
				uint32_t q = static_cast<uint32_t>(delta);
				for (uint32_t k = PUNY_BASE;; k += PUNY_BASE) {
					uint32_t t = puny_threshold(k, bias);
					if (q < t) {
						break;
					}
					output.push_back(puny_digit(t + (q - t) % (PUNY_BASE - t)));
					q = (q - t) / (PUNY_BASE - t);
				}
				output.push_back(puny_digit(q));
				bias = puny_adapt(static_cast<uint32_t>(delta), handled + 1, handled == basic);
				delta = 0;
				handled++;
			}
		}
		delta++;
		n++;
	}
	return output;
}

static std::optional<std::vector<uint32_t>> punycode_decode(std::string_view input)
{
	std::vector<uint32_t> output;
	size_t last_hyphen = input.rfind('-');
	size_t at = 0;
	if (last_hyphen != std::string_view::npos && last_hyphen > 0) {
		for (size_t i = 0; i < last_hyphen; i++) {
			if (static_cast<unsigned char>(input[i]) >= 0x80) {
				return std::nullopt;
			}
			output.push_back(static_cast<unsigned char>(input[i]));
		}
		at = last_hyphen + 1;
	}
	uint32_t n = PUNY_INITIAL_N;
	uint64_t i = 0;
	uint32_t bias = PUNY_INITIAL_BIAS;
	while (at < input.size()) {
		uint64_t old_i = i;
		uint64_t w = 1;
		for (uint32_t k = PUNY_BASE;; k += PUNY_BASE) {
			if (at >= input.size()) {
				return std::nullopt;
			}
			char c = input[at++];
			uint32_t digit;
			if (c >= '0' && c <= '9') {
				digit = static_cast<uint32_t>(c - '0' + 26);
			} else if (c >= 'a' && c <= 'z') {
				digit = static_cast<uint32_t>(c - 'a');
			} else if (c >= 'A' && c <= 'Z') {
				digit = static_cast<uint32_t>(c - 'A');
			} else {
				return std::nullopt;
			}
			i += digit * w;
			if (i > UINT32_MAX) {
				return std::nullopt;
			}
			uint32_t t = puny_threshold(k, bias);
			if (digit < t) {
				break;
			}
			w *= PUNY_BASE - t;
			if (w > UINT32_MAX) {
				return std::nullopt;
			}
		}
		uint32_t points = static_cast<uint32_t>(output.size() + 1);
		bias = puny_adapt(static_cast<uint32_t>(i - old_i), points, old_i == 0);
		if (i / points > UINT32_MAX - n) {
			return std::nullopt;
		}
		n += static_cast<uint32_t>(i / points);
		i %= points;
		if (n > 0x10FFFF || (n >= 0xD800 && n <= 0xDFFF)) {
			return std::nullopt;
		}
		output.insert(output.begin() + static_cast<std::ptrdiff_t>(i), n);
		i++;
	}
	return output;
}

/* -- Hosts --------------------------------------------------------------- */

/* The standard's "domain to ASCII", without UTS #46's mapping beyond ASCII
 * case and the full stops it maps to '.' */
static std::optional<std::string> domain_to_ascii(std::string_view domain)
{
	std::vector<uint32_t> points = code_points(domain);
	for (uint32_t &c : points) {
		if (c >= 'A' && c <= 'Z') {
			c = c - 'A' + 'a';
		} else if (c == 0x3002 || c == 0xFF0E || c == 0xFF61) {
			c = '.';
		} else if (c == 0xFFFD) {
			return std::nullopt;
		}
	}
	std::string result;
	std::vector<uint32_t> label;
	auto finish_label = [&]() -> bool {
		bool is_ascii = std::all_of(label.begin(), label.end(), [](uint32_t c) { return c < 0x80; });
		if (is_ascii) {
			std::string text;
			for (uint32_t c : label) {
				text.push_back(static_cast<char>(c));
			}
			if (auto m = Patterns::punycodeLabel(text)) {
				/* (a label of "xn--" alone decodes to nothing, which is
				 * allowed) */
				if (!punycode_decode(view(m.get<1>()))) {
					return false;
				}
			}
			result += text;
		} else {
			auto encoded = punycode_encode(label);
			if (!encoded) {
				return false;
			}
			result += "xn--" + *encoded;
		}
		label.clear();
		return true;
	};
	for (uint32_t c : points) {
		if (c == '.') {
			if (!finish_label()) {
				return std::nullopt;
			}
			result.push_back('.');
		} else {
			label.push_back(c);
		}
	}
	if (!finish_label() || result.empty() || Patterns::forbiddenDomain(result)) {
		return std::nullopt;
	}
	return result;
}

/* An IPv4 address's part: decimal, 0x hexadecimal or 0 octal; values past
 * 2^32 are kept as 2^32 + 1 (too big either way) */
static std::optional<uint64_t> ipv4_number(std::string_view text)
{
	constexpr uint64_t TOO_BIG = (1ULL << 32) + 1;
	auto accumulate = [&](std::string_view digits, uint64_t radix) {
		uint64_t value = 0;
		for (char c : digits) {
			value = std::min<uint64_t>(value * radix + static_cast<uint64_t>(hex_value(c)), TOO_BIG);
		}
		return value;
	};
	if (text.empty()) {
		return std::nullopt;
	}
	if (auto m = Patterns::ipv4Hex(text)) {
		return accumulate(view(m.get<1>()), 16);
	}
	if (text.size() >= 2 && text[0] == '0') {
		if (auto m = Patterns::ipv4Octal(text)) {
			return accumulate(view(m.get<1>()), 8);
		}
		return std::nullopt;
	}
	if (Patterns::ipv4Decimal(text)) {
		return accumulate(text, 10);
	}
	return std::nullopt;
}

static std::vector<std::string_view> split_dots(std::string_view text)
{
	std::vector<std::string_view> parts;
	size_t start = 0;
	for (size_t at = 0; at <= text.size(); at++) {
		if (at == text.size() || text[at] == '.') {
			parts.push_back(text.substr(start, at - start));
			start = at + 1;
		}
	}
	return parts;
}

static bool ends_in_a_number(std::string_view text)
{
	std::vector<std::string_view> parts = split_dots(text);
	if (parts.back().empty()) {
		if (parts.size() == 1) {
			return false;
		}
		parts.pop_back();
	}
	std::string_view last = parts.back();
	return (!last.empty() && Patterns::ipv4Decimal(last)) || ipv4_number(last).has_value();
}

static std::optional<std::string> ipv4_host(std::string_view text)
{
	std::vector<std::string_view> parts = split_dots(text);
	if (parts.back().empty() && parts.size() > 1) {
		parts.pop_back();
	}
	if (parts.size() > 4) {
		return std::nullopt;
	}
	std::vector<uint64_t> numbers;
	for (std::string_view part : parts) {
		auto number = ipv4_number(part);
		if (!number) {
			return std::nullopt;
		}
		numbers.push_back(*number);
	}
	for (size_t i = 0; i + 1 < numbers.size(); i++) {
		if (numbers[i] > 255) {
			return std::nullopt;
		}
	}
	uint64_t limit = 1ULL << (8 * (5 - numbers.size()));
	if (numbers.back() >= limit) {
		return std::nullopt;
	}
	uint64_t address = numbers.back();
	for (size_t i = 0; i + 1 < numbers.size(); i++) {
		address += numbers[i] << (8 * (3 - i));
	}
	char text_address[16];
	snprintf(text_address, sizeof text_address, "%u.%u.%u.%u", static_cast<unsigned>((address >> 24) & 0xFF),
		static_cast<unsigned>((address >> 16) & 0xFF), static_cast<unsigned>((address >> 8) & 0xFF),
		static_cast<unsigned>(address & 0xFF));
	return std::string(text_address);
}

/* One side of an IPv6 address's "::": its pieces, an IPv4 address last if
 * it may have one */
static std::optional<std::vector<uint16_t>> ipv6_pieces(std::string_view text, bool may_end_in_ipv4)
{
	std::vector<uint16_t> pieces;
	if (text.empty()) {
		return pieces;
	}
	size_t start = 0;
	for (size_t at = 0; at <= text.size(); at++) {
		if (at != text.size() && text[at] != ':') {
			continue;
		}
		std::string_view piece = text.substr(start, at - start);
		start = at + 1;
		if (Patterns::ipv6Piece(piece)) {
			uint16_t value = 0;
			for (char c : piece) {
				value = static_cast<uint16_t>(value * 16 + hex_value(c));
			}
			pieces.push_back(value);
		} else if (auto m = Patterns::ipv6Ipv4(piece); m && at == text.size() && may_end_in_ipv4) {
			unsigned bytes[4] = {
				m.get<1>().to_number<unsigned>(), m.get<2>().to_number<unsigned>(),
				m.get<3>().to_number<unsigned>(), m.get<4>().to_number<unsigned>(),
			};
			for (unsigned byte : bytes) {
				if (byte > 255) {
					return std::nullopt;
				}
			}
			pieces.push_back(static_cast<uint16_t>(bytes[0] << 8 | bytes[1]));
			pieces.push_back(static_cast<uint16_t>(bytes[2] << 8 | bytes[3]));
		} else {
			return std::nullopt;
		}
	}
	return pieces;
}

static std::optional<std::string> ipv6_host(std::string_view text)
{
	std::array<uint16_t, 8> address{};
	size_t compress = text.find("::");
	if (compress != std::string_view::npos && text.find("::", compress + 1) != std::string_view::npos) {
		return std::nullopt;
	}
	if (compress == std::string_view::npos) {
		auto pieces = ipv6_pieces(text, true);
		if (!pieces || pieces->size() != 8) {
			return std::nullopt;
		}
		std::copy(pieces->begin(), pieces->end(), address.begin());
	} else {
		auto left = ipv6_pieces(text.substr(0, compress), false);
		auto right = ipv6_pieces(text.substr(compress + 2), true);
		if (!left || !right || left->size() + right->size() > 7) {
			return std::nullopt;
		}
		for (size_t i = 0; i < left->size(); i++) {
			address[i] = (*left)[i];
		}
		for (size_t i = 0; i < right->size(); i++) {
			address[8 - right->size() + i] = (*right)[i];
		}
	}
	/* the first longest run of more than one zero piece is "::" */
	size_t best_start = 8;
	size_t best_length = 1;
	for (size_t i = 0; i < 8;) {
		size_t j = i;
		while (j < 8 && address[j] == 0) {
			j++;
		}
		if (j - i > best_length) {
			best_start = i;
			best_length = j - i;
		}
		i = j == i ? i + 1 : j;
	}
	std::string result = "[";
	for (size_t i = 0; i < 8; i++) {
		if (i == best_start) {
			result += i == 0 ? "::" : ":";
			i += best_length - 1;
			continue;
		}
		char piece[8];
		snprintf(piece, sizeof piece, "%x", address[i]);
		result += piece;
		if (i != 7) {
			result += ":";
		}
	}
	result += "]";
	return result;
}

/* The standard's host parser, serialized */
static std::optional<std::string> parse_host(std::string_view input, bool is_opaque)
{
	if (!input.empty() && input.front() == '[') {
		if (input.back() != ']' || input.size() < 2) {
			return std::nullopt;
		}
		return ipv6_host(input.substr(1, input.size() - 2));
	}
	if (is_opaque) {
		if (Patterns::forbiddenHost(input)) {
			return std::nullopt;
		}
		return percent_encode(input, EncodeSet::C0_CONTROL);
	}
	auto ascii = domain_to_ascii(percent_decode(input));
	if (!ascii) {
		return std::nullopt;
	}
	if (ends_in_a_number(*ascii)) {
		return ipv4_host(*ascii);
	}
	return ascii;
}

/* A port's digits; nullopt for one past 65535 */
static std::optional<uint32_t> parse_port(std::string_view digits)
{
	uint32_t value = 0;
	for (char c : digits) {
		value = value * 10 + static_cast<uint32_t>(c - '0');
		if (value > 65535) {
			return std::nullopt;
		}
	}
	return value;
}

static void set_port(Record &url, uint32_t port)
{
	auto default_value = default_port(url.scheme);
	if (default_value && static_cast<uint32_t>(*default_value) == port) {
		url.port.reset();
	} else {
		url.port = static_cast<uint16_t>(port);
	}
}

/* -- Paths --------------------------------------------------------------- */

static void shorten_path(Record &url)
{
	if (url.scheme == "file" && url.path.size() == 1 && Patterns::normalizedWindowsDriveLetter(url.path[0])) {
		return;
	}
	if (!url.path.empty()) {
		url.path.pop_back();
	}
}

/* The path state on its segments: text from where it starts to the path's
 * end; the last segment ends without a slash */
static void add_segments(Record &url, std::string_view text)
{
	bool special = is_special(url.scheme);
	std::vector<std::string_view> parts;
	if (special) {
		for (auto part : Patterns::segmentsSpecial(text)) {
			parts.push_back(view(part));
		}
	} else {
		for (auto part : Patterns::segments(text)) {
			parts.push_back(view(part));
		}
	}
	if (parts.empty()) {
		parts.push_back(std::string_view());
	}
	for (size_t i = 0; i < parts.size(); i++) {
		bool is_slash_after = i + 1 < parts.size();
		std::string buffer = percent_encode(parts[i], EncodeSet::PATH);
		if (Patterns::doubleDot(buffer)) {
			shorten_path(url);
			if (!is_slash_after) {
				url.path.emplace_back();
			}
		} else if (Patterns::singleDot(buffer)) {
			if (!is_slash_after) {
				url.path.emplace_back();
			}
		} else {
			if (url.scheme == "file" && url.path.empty() && Patterns::windowsDriveLetter(buffer)) {
				buffer[1] = ':';
			}
			url.path.push_back(std::move(buffer));
		}
	}
}

/* The query's and fragment's parts of text from a '?' or '#' on */
static void add_query_and_fragment(Record &url, std::string_view text)
{
	auto m = Patterns::pathQueryFragment(text);
	EncodeSet query_set = is_special(url.scheme) ? EncodeSet::SPECIAL_QUERY : EncodeSet::QUERY;
	if (m.get<2>()) {
		url.query = percent_encode(view(m.get<2>()), query_set);
	}
	if (m.get<3>()) {
		url.fragment = percent_encode(view(m.get<3>()), EncodeSet::FRAGMENT);
	}
}

/* The path state on text: the path, then the query and the fragment */
static void path_query_fragment(Record &url, std::string_view text)
{
	auto m = Patterns::pathQueryFragment(text);
	add_segments(url, view(m.get<1>()));
	add_query_and_fragment(url, text);
}

/* The path start state (no override) on text */
static void path_start(Record &url, std::string_view text)
{
	if (is_special(url.scheme)) {
		if (!text.empty() && (text[0] == '/' || text[0] == '\\')) {
			text.remove_prefix(1);
		}
		path_query_fragment(url, text);
		return;
	}
	if (text.empty()) {
		return;
	}
	if (text[0] == '?' || text[0] == '#') {
		add_query_and_fragment(url, text);
		return;
	}
	if (text[0] == '/') {
		text.remove_prefix(1);
	}
	path_query_fragment(url, text);
}

/* -- The parser's states ------------------------------------------------- */

/* The host and port of an authority, then the path start state on rest */
static bool host_port_path(Record &url, std::string_view host_port, std::string_view rest)
{
	bool special = is_special(url.scheme);
	auto m = Patterns::hostPort(host_port);
	std::string_view host_text = view(m.get<1>());
	if (m.get<2>()) {
		if (host_text.empty()) {
			return false;
		}
		auto host = parse_host(host_text, !special);
		if (!host) {
			return false;
		}
		url.host = std::move(*host);
		std::string_view port_text = view(m.get<2>());
		if (!Patterns::digits(port_text)) {
			return false;
		}
		if (!port_text.empty()) {
			auto port = parse_port(port_text);
			if (!port) {
				return false;
			}
			set_port(url, *port);
		}
	} else {
		if (special && host_text.empty()) {
			return false;
		}
		auto host = parse_host(host_text, !special);
		if (!host) {
			return false;
		}
		url.host = std::move(*host);
	}
	path_start(url, rest);
	return true;
}

/* The authority state on text (after the slashes) */
static bool authority(Record &url, std::string_view text)
{
	bool special = is_special(url.scheme);
	size_t end = authority_end(text, special);
	std::string_view authority_text = text.substr(0, end);
	auto m = Patterns::credentialsHost(authority_text);
	if (m.get<1>()) {
		auto credentials = Patterns::usernamePassword(view(m.get<1>()));
		url.username = percent_encode(view(credentials.get<1>()), EncodeSet::USERINFO);
		if (credentials.get<2>()) {
			url.password = percent_encode(view(credentials.get<2>()), EncodeSet::USERINFO);
		}
		if (view(m.get<2>()).empty()) {
			return false;
		}
	}
	return host_port_path(url, view(m.get<2>()), text.substr(end));
}

/* The special authority ignore slashes state */
static bool authority_after_slashes(Record &url, std::string_view text)
{
	auto m = Patterns::leadingSlashes(text);
	text.remove_prefix(view(m).size());
	return authority(url, text);
}

static void copy_authority(Record &url, const Record &base)
{
	url.username = base.username;
	url.password = base.password;
	url.host = base.host;
	url.port = base.port;
}

/* The relative state on text, against base */
static bool relative(Record &url, std::string_view text, const Record &base)
{
	url.scheme = base.scheme;
	bool special = is_special(url.scheme);
	if (!text.empty() && (text[0] == '/' || (special && text[0] == '\\'))) {
		/* the relative slash state */
		text.remove_prefix(1);
		if (special && !text.empty() && (text[0] == '/' || text[0] == '\\')) {
			return authority_after_slashes(url, text.substr(1));
		}
		if (!special && !text.empty() && text[0] == '/') {
			return authority(url, text.substr(1));
		}
		copy_authority(url, base);
		path_query_fragment(url, text);
		return true;
	}
	copy_authority(url, base);
	url.path = base.path;
	url.query = base.query;
	if (text.empty()) {
		return true;
	}
	if (text[0] == '?' || text[0] == '#') {
		add_query_and_fragment(url, text);
		return true;
	}
	url.query.reset();
	shorten_path(url);
	path_query_fragment(url, text);
	return true;
}

/* The file host state on text (after "//"), without an override */
static bool file_host(Record &url, std::string_view text)
{
	size_t end = authority_end(text, true);
	std::string_view buffer = text.substr(0, end);
	if (Patterns::windowsDriveLetter(buffer)) {
		/* a drive letter, not a host: the path's first segment */
		path_query_fragment(url, text);
		return true;
	}
	if (buffer.empty()) {
		url.host = "";
		path_start(url, text.substr(end));
		return true;
	}
	auto host = parse_host(buffer, false);
	if (!host) {
		return false;
	}
	url.host = *host == "localhost" ? "" : std::move(*host);
	path_start(url, text.substr(end));
	return true;
}

/* The file state on text (after "file:", or all of it against a file:
 * base); base is a file: URL or none */
static bool file(Record &url, std::string_view text, const Record *base)
{
	url.scheme = "file";
	url.host = "";
	if (!text.empty() && (text[0] == '/' || text[0] == '\\')) {
		/* the file slash state */
		text.remove_prefix(1);
		if (!text.empty() && (text[0] == '/' || text[0] == '\\')) {
			return file_host(url, text.substr(1));
		}
		if (base != nullptr) {
			url.host = base->host;
			if (!Patterns::startsWithWindowsDriveLetter(text) && !base->path.empty() &&
					Patterns::normalizedWindowsDriveLetter(base->path[0])) {
				url.path.push_back(base->path[0]);
			}
		}
		path_query_fragment(url, text);
		return true;
	}
	if (base != nullptr) {
		url.host = base->host;
		url.path = base->path;
		url.query = base->query;
		if (text.empty()) {
			return true;
		}
		if (text[0] == '?' || text[0] == '#') {
			add_query_and_fragment(url, text);
			return true;
		}
		url.query.reset();
		if (!Patterns::startsWithWindowsDriveLetter(text)) {
			shorten_path(url);
		} else {
			url.path.clear();
		}
	}
	path_query_fragment(url, text);
	return true;
}

/* The opaque path state on text (after "scheme:") */
static void opaque_path(Record &url, std::string_view text)
{
	auto m = Patterns::pathQueryFragment(text);
	std::string_view path = view(m.get<1>());
	bool is_followed = m.get<2>() || m.get<3>();
	url.has_opaque_path = true;
	/* a space just before the query or fragment is %20 */
	if (is_followed && !path.empty() && path.back() == ' ') {
		url.opaque_path = percent_encode(path.substr(0, path.size() - 1), EncodeSet::C0_CONTROL) + "%20";
	} else {
		url.opaque_path = percent_encode(path, EncodeSet::C0_CONTROL);
	}
	add_query_and_fragment(url, text);
}

static std::optional<Record> parse_text(std::string_view text, const Record *base)
{
	Record url;
	if (auto m = Patterns::scheme(text)) {
		url.scheme = lower_ascii(view(m.get<1>()));
		std::string_view rest = text.substr(view(m).size());
		if (url.scheme == "file") {
			bool ok = file(url, rest, base != nullptr && base->scheme == "file" ? base : nullptr);
			return ok ? std::optional<Record>(std::move(url)) : std::nullopt;
		}
		bool ok;
		if (is_special(url.scheme)) {
			bool is_relative = base != nullptr && base->scheme == url.scheme && rest.substr(0, 2) != "//";
			ok = is_relative ? relative(url, rest, *base) : authority_after_slashes(url, rest);
		} else if (rest.substr(0, 2) == "//") {
			ok = authority(url, rest.substr(2));
		} else if (!rest.empty() && rest[0] == '/') {
			path_query_fragment(url, rest.substr(1));
			ok = true;
		} else {
			opaque_path(url, rest);
			ok = true;
		}
		return ok ? std::optional<Record>(std::move(url)) : std::nullopt;
	}
	/* the no scheme state */
	if (base == nullptr) {
		return std::nullopt;
	}
	if (base->has_opaque_path) {
		if (text.empty() || text[0] != '#') {
			return std::nullopt;
		}
		url.scheme = base->scheme;
		url.has_opaque_path = true;
		url.opaque_path = base->opaque_path;
		url.query = base->query;
		url.fragment = percent_encode(text.substr(1), EncodeSet::FRAGMENT);
		return url;
	}
	bool ok = base->scheme == "file" ? file(url, text, base) : relative(url, text, *base);
	return ok ? std::optional<Record>(std::move(url)) : std::nullopt;
}

/* -- The setters' overrides ---------------------------------------------- */

static bool override_scheme(Record &url, std::string_view text)
{
	auto m = Patterns::scheme(text);
	if (!m) {
		return false;
	}
	std::string scheme = lower_ascii(view(m.get<1>()));
	if (is_special(url.scheme) != is_special(scheme)) {
		return true;
	}
	if ((!url.username.empty() || !url.password.empty() || url.port) && scheme == "file") {
		return true;
	}
	if (url.scheme == "file" && url.host && url.host->empty()) {
		return true;
	}
	url.scheme = scheme;
	auto default_value = default_port(scheme);
	if (url.port && default_value && *url.port == *default_value) {
		url.port.reset();
	}
	return true;
}

/* The host or hostname state with an override */
static bool override_host(Record &url, std::string_view text, bool is_hostname)
{
	bool special = is_special(url.scheme);
	if (url.scheme == "file") {
		size_t end = authority_end(text, true);
		std::string_view buffer = text.substr(0, end);
		if (buffer.empty()) {
			url.host = "";
			return true;
		}
		auto host = parse_host(buffer, false);
		if (!host) {
			return false;
		}
		url.host = *host == "localhost" ? "" : std::move(*host);
		return true;
	}
	size_t end = authority_end(text, special);
	auto m = Patterns::hostPort(text.substr(0, end));
	std::string_view host_text = view(m.get<1>());
	if (m.get<2>()) {
		if (host_text.empty() || is_hostname) {
			return false;
		}
		auto host = parse_host(host_text, !special);
		if (!host) {
			return false;
		}
		url.host = std::move(*host);
		/* the port state with an override: its leading digits */
		std::string_view digits = view(Patterns::leadingDigits(view(m.get<2>())));
		if (digits.empty()) {
			return false;
		}
		auto port = parse_port(digits);
		if (!port) {
			return false;
		}
		set_port(url, *port);
		return true;
	}
	if (special && host_text.empty()) {
		return false;
	}
	if (host_text.empty() && (!url.username.empty() || !url.password.empty() || url.port)) {
		return false;
	}
	auto host = parse_host(host_text, !special);
	if (!host) {
		return false;
	}
	url.host = std::move(*host);
	return true;
}

/* The path start state with an override ('?' and '#' are the path's) */
static void override_path(Record &url, std::string_view text)
{
	if (is_special(url.scheme)) {
		if (!text.empty() && (text[0] == '/' || text[0] == '\\')) {
			text.remove_prefix(1);
		}
		add_segments(url, text);
		return;
	}
	if (!text.empty()) {
		if (text[0] == '/') {
			text.remove_prefix(1);
		}
		add_segments(url, text);
		return;
	}
	if (!url.host) {
		url.path.emplace_back();
	}
}

}

/* -- The interface ------------------------------------------------------- */

bool is_special(std::string_view scheme)
{
	return scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss" || scheme == "ftp" ||
		scheme == "file";
}

std::optional<Record> parse(std::string_view input, const Record *base)
{
	std::string text = detail::remove_tabs_and_newlines(detail::trim_c0_and_spaces(input));
	return detail::parse_text(text, base);
}

bool parse_with_override(std::string_view input, Record &url, State state)
{
	std::string text = detail::remove_tabs_and_newlines(input);
	switch (state) {
	case State::SCHEME_START:
		return detail::override_scheme(url, text);
	case State::HOST:
		return detail::override_host(url, text, false);
	case State::HOSTNAME:
		return detail::override_host(url, text, true);
	case State::PORT: {
		std::string_view digits = detail::view(detail::Patterns::leadingDigits(std::string_view(text)));
		if (digits.empty()) {
			return false;
		}
		auto port = detail::parse_port(digits);
		if (!port) {
			return false;
		}
		detail::set_port(url, *port);
		return true;
	}
	case State::PATH_START:
		detail::override_path(url, text);
		return true;
	case State::QUERY:
		url.query = percent_encode(text, is_special(url.scheme) ? EncodeSet::SPECIAL_QUERY : EncodeSet::QUERY);
		return true;
	case State::FRAGMENT:
		url.fragment = percent_encode(text, EncodeSet::FRAGMENT);
		return true;
	default:
		return false;
	}
}

std::string serialize_path(const Record &url)
{
	if (url.has_opaque_path) {
		return url.opaque_path;
	}
	std::string result;
	for (const std::string &segment : url.path) {
		result += "/";
		result += segment;
	}
	return result;
}

std::string serialize(const Record &url, bool exclude_fragment)
{
	std::string result = url.scheme + ":";
	if (url.host) {
		result += "//";
		if (!url.username.empty() || !url.password.empty()) {
			result += url.username;
			if (!url.password.empty()) {
				result += ":" + url.password;
			}
			result += "@";
		}
		result += *url.host;
		if (url.port) {
			result += ":" + std::to_string(*url.port);
		}
	}
	if (!url.host && !url.has_opaque_path && url.path.size() > 1 && url.path[0].empty()) {
		result += "/.";
	}
	result += serialize_path(url);
	if (url.query) {
		result += "?" + *url.query;
	}
	if (!exclude_fragment && url.fragment) {
		result += "#" + *url.fragment;
	}
	return result;
}

std::string serialize_origin(const Record &url)
{
	if (url.scheme == "blob") {
		auto path_url = parse(serialize_path(url));
		if (path_url && (path_url->scheme == "http" || path_url->scheme == "https")) {
			return serialize_origin(*path_url);
		}
		return "null";
	}
	if (url.scheme == "http" || url.scheme == "https" || url.scheme == "ws" || url.scheme == "wss" ||
			url.scheme == "ftp") {
		std::string result = url.scheme + "://" + url.host.value_or("");
		if (url.port) {
			result += ":" + std::to_string(*url.port);
		}
		return result;
	}
	return "null";
}

bool cannot_have_credentials_or_port(const Record &url)
{
	return !url.host || url.host->empty() || url.scheme == "file";
}

void strip_trailing_spaces_from_opaque_path(Record &url)
{
	if (!url.has_opaque_path || url.fragment || url.query) {
		return;
	}
	while (!url.opaque_path.empty() && url.opaque_path.back() == ' ') {
		url.opaque_path.pop_back();
	}
}

std::string percent_encode(std::string_view text, EncodeSet set, bool space_as_plus)
{
	static const char HEX[] = "0123456789ABCDEF";
	std::string result;
	result.reserve(text.size());
	for (char c : text) {
		auto byte = static_cast<unsigned char>(c);
		if (space_as_plus && byte == ' ') {
			result.push_back('+');
		} else if (detail::is_in_set(byte, set)) {
			result.push_back('%');
			result.push_back(HEX[byte >> 4]);
			result.push_back(HEX[byte & 0x0F]);
		} else {
			result.push_back(c);
		}
	}
	return result;
}

std::string percent_decode(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (size_t at = 0; at < text.size(); at++) {
		if (text[at] == '%' && at + 2 < text.size() && detail::hex_value(text[at + 1]) >= 0 &&
				detail::hex_value(text[at + 2]) >= 0) {
			result.push_back(static_cast<char>(detail::hex_value(text[at + 1]) * 16 + detail::hex_value(text[at + 2])));
			at += 2;
		} else {
			result.push_back(text[at]);
		}
	}
	return result;
}

std::string get(const Record &url, Component component)
{
	switch (component) {
	case Component::HREF:
		return serialize(url);
	case Component::ORIGIN:
		return serialize_origin(url);
	case Component::PROTOCOL:
		return url.scheme + ":";
	case Component::USERNAME:
		return url.username;
	case Component::PASSWORD:
		return url.password;
	case Component::HOST:
		if (!url.host) {
			return "";
		}
		return url.port ? *url.host + ":" + std::to_string(*url.port) : *url.host;
	case Component::HOSTNAME:
		return url.host.value_or("");
	case Component::PORT:
		return url.port ? std::to_string(*url.port) : "";
	case Component::PATHNAME:
		return serialize_path(url);
	case Component::SEARCH:
		return url.query && !url.query->empty() ? "?" + *url.query : "";
	case Component::HASH:
		return url.fragment && !url.fragment->empty() ? "#" + *url.fragment : "";
	}
	return "";
}

void set(Record &url, Component component, std::string_view value)
{
	std::string text = scalar_value_string(value);
	switch (component) {
	case Component::HREF:
	case Component::ORIGIN:
		return;
	case Component::PROTOCOL:
		parse_with_override(text + ":", url, State::SCHEME_START);
		return;
	case Component::USERNAME:
		if (!cannot_have_credentials_or_port(url)) {
			url.username = percent_encode(text, EncodeSet::USERINFO);
		}
		return;
	case Component::PASSWORD:
		if (!cannot_have_credentials_or_port(url)) {
			url.password = percent_encode(text, EncodeSet::USERINFO);
		}
		return;
	case Component::HOST:
		if (!url.has_opaque_path) {
			parse_with_override(text, url, State::HOST);
		}
		return;
	case Component::HOSTNAME:
		if (!url.has_opaque_path) {
			parse_with_override(text, url, State::HOSTNAME);
		}
		return;
	case Component::PORT:
		if (cannot_have_credentials_or_port(url)) {
			return;
		}
		if (text.empty()) {
			url.port.reset();
		} else {
			parse_with_override(text, url, State::PORT);
		}
		return;
	case Component::PATHNAME:
		if (!url.has_opaque_path) {
			url.path.clear();
			parse_with_override(text, url, State::PATH_START);
		}
		return;
	case Component::SEARCH:
		if (text.empty()) {
			url.query.reset();
			strip_trailing_spaces_from_opaque_path(url);
			return;
		}
		parse_with_override(text[0] == '?' ? std::string_view(text).substr(1) : std::string_view(text), url,
			State::QUERY);
		return;
	case Component::HASH:
		if (text.empty()) {
			url.fragment.reset();
			strip_trailing_spaces_from_opaque_path(url);
			return;
		}
		parse_with_override(text[0] == '#' ? std::string_view(text).substr(1) : std::string_view(text), url,
			State::FRAGMENT);
		return;
	}
}

Pairs parse_form(std::string_view text)
{
	Pairs pairs;
	for (auto part : detail::Patterns::formPairs(text)) {
		std::string_view sequence = detail::view(part);
		if (sequence.empty()) {
			continue;
		}
		auto m = detail::Patterns::formPair(sequence);
		auto decode = [](std::string_view raw) {
			std::string plus(raw);
			std::replace(plus.begin(), plus.end(), '+', ' ');
			return scalar_value_string(percent_decode(plus));
		};
		pairs.emplace_back(decode(detail::view(m.get<1>())), decode(detail::view(m.get<2>())));
	}
	return pairs;
}

std::string serialize_form(const Pairs &pairs)
{
	std::string result;
	for (const auto &[name, value] : pairs) {
		if (!result.empty()) {
			result += "&";
		}
		result += percent_encode(name, EncodeSet::FORM, true);
		result += "=";
		result += percent_encode(value, EncodeSet::FORM, true);
	}
	return result;
}

void sort_form(Pairs &pairs)
{
	auto utf16 = [](const std::string &text) {
		std::u16string units;
		for (uint32_t c : detail::code_points(text)) {
			if (c >= 0x10000) {
				units.push_back(static_cast<char16_t>(0xD800 + ((c - 0x10000) >> 10)));
				units.push_back(static_cast<char16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
			} else {
				units.push_back(static_cast<char16_t>(c));
			}
		}
		return units;
	};
	std::stable_sort(pairs.begin(), pairs.end(),
		[&](const auto &a, const auto &b) { return utf16(a.first) < utf16(b.first); });
}

std::string scalar_value_string(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (uint32_t c : detail::code_points(text)) {
		detail::append_utf8(result, c);
	}
	return result;
}

}
