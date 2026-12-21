/* NetSurf on QOS: the WHATWG URL Standard's parsing, plain C++ (no
 * JavaScript; dukky_url.cpp gives it to scripts as URL and
 * URLSearchParams). Strings are UTF-8; what the standard takes as a
 * USVString has its lone surrogates replaced (U+FFFD) by the caller.
 *
 * Not here: UTS #46's mapping of domains (case folding beyond ASCII,
 * normalisation): a non-ASCII label is lower cased in ASCII and encoded as
 * Punycode as it is; "xn--" labels are checked by decoding them. */
#ifndef DUKKY_URL_PARSER_H
#define DUKKY_URL_PARSER_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace url {

/* A URL record; host is serialized ("[...]" for IPv6), absent or empty */
struct Record {
	std::string scheme;
	std::string username;
	std::string password;
	std::optional<std::string> host;
	std::optional<uint16_t> port;
	std::vector<std::string> path;
	bool has_opaque_path = false;
	std::string opaque_path;
	std::optional<std::string> query;
	std::optional<std::string> fragment;
};

enum class State {
	SCHEME_START,
	SCHEME,
	NO_SCHEME,
	SPECIAL_RELATIVE_OR_AUTHORITY,
	PATH_OR_AUTHORITY,
	RELATIVE,
	RELATIVE_SLASH,
	SPECIAL_AUTHORITY_SLASHES,
	SPECIAL_AUTHORITY_IGNORE_SLASHES,
	AUTHORITY,
	HOST,
	HOSTNAME,
	PORT,
	FILE,
	FILE_SLASH,
	FILE_HOST,
	PATH_START,
	PATH,
	OPAQUE_PATH,
	QUERY,
	FRAGMENT,
};

/* The basic URL parser: input against base (or none) into a new record;
 * nullopt for failure */
std::optional<Record> parse(std::string_view input, const Record *base = nullptr);

/* The basic URL parser with a state override, on url (a setter); false for
 * failure (url may be changed then, as the standard's is) */
bool parse_with_override(std::string_view input, Record &url, State state);

std::string serialize(const Record &url, bool exclude_fragment = false);
std::string serialize_path(const Record &url);
std::string serialize_origin(const Record &url);

bool is_special(std::string_view scheme);
/* Credentials and a port can't be set (no host, an empty one, file:) */
bool cannot_have_credentials_or_port(const Record &url);
/* The standard's "potentially strip trailing spaces from an opaque path" */
void strip_trailing_spaces_from_opaque_path(Record &url);

enum class EncodeSet { C0_CONTROL, FRAGMENT, QUERY, SPECIAL_QUERY, PATH, USERINFO, COMPONENT, FORM };
std::string percent_encode(std::string_view text, EncodeSet set, bool space_as_plus = false);
std::string percent_decode(std::string_view text);

/* The URL API's components (getters and setters) */
enum class Component { HREF, ORIGIN, PROTOCOL, USERNAME, PASSWORD, HOST, HOSTNAME, PORT, PATHNAME, SEARCH, HASH };

std::string get(const Record &url, Component component);
/* A setter (not HREF, ORIGIN): changes url as the URL API's does */
void set(Record &url, Component component, std::string_view value);

/* application/x-www-form-urlencoded */
using Pairs = std::vector<std::pair<std::string, std::string>>;
Pairs parse_form(std::string_view text);
std::string serialize_form(const Pairs &pairs);
/* Stable, by the names' UTF-16 code units (URLSearchParams.sort) */
void sort_form(Pairs &pairs);

/* UTF-8 with invalid sequences (and QuickJS's lone surrogates) as U+FFFD */
std::string scalar_value_string(std::string_view text);

}

#endif
