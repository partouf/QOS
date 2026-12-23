#pragma once

// Where the service is and how to reach it: read from a settings file
// (etc/bindist.conf on QOS, Docs/Packages.md), a line each, a word and its
// value, '#' starts a comment:
//
//   url      https://api.bindist.eu/v1   the API's base, up to and with /v1
//   key      TENANT.SECRET                the read-only customer key
//   channel  Test                         optional: X-Channel (disabled versions too)
//   ca       /etc/ssl/cert.pem            optional: the CA bundle for HTTPS
//
// Other words are kept for the caller (Settings::other: pkg's release and
// arch). Pure: the host tests read it too.

#include "bindist/types.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bindist {

struct Settings {
	std::string url;	// without a trailing '/'
	std::string key;	// never printed
	std::string channel;
	std::string ca_file;
	std::vector<std::pair<std::string, std::string>> other;

	// The value of an other word; empty if there is none
	std::string_view value_of(std::string_view word) const;
};

// The settings in text; SETTINGS errors name the line
Result<Settings> parse_settings(std::string_view text);

} // namespace bindist
