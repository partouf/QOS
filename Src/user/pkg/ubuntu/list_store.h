#pragma once

// Ubuntu's package lists on this machine (data/var/pkg/ubuntu): fetched by
// pkg update from a mirror over plain HTTP, as apt does: what counts is
// Ubuntu's signature of the release file, which has every list's SHA-256.
// A list that is still the same isn't fetched again, and a release file
// older than the last one is refused.

#include "package_list.h"

#include "bindist/client.h"
#include "bindist/settings.h"

#include <string>
#include <string_view>

namespace pkg::ubuntu {

// The mirror: the settings' "ubuntu-mirror", else Ubuntu's own; empty: "off"
std::string mirror_of(const bindist::Settings &settings);

// False if a list couldn't be brought up to date (said on the error stream)
bool update_lists(bindist::Client &client, std::string_view mirror);

// The lists as last fetched
PackageList read_lists();

} // namespace pkg::ubuntu
