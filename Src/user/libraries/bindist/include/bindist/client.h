#pragma once

// A client of the BinDist API (https://docs.bindist.eu/api/overview.html)
// for QOS's programs, on libcurl (lib/libcurl.so) and the module fs:
// libbindist.a, linked into the program (Docs/Packages.md).
//
//   auto settings = bindist::read_settings("etc/bindist.conf");
//   bindist::Client client{*settings};
//   auto apps = client.applications({.tags = {"qos-1", "x86_64"}});
//   auto files = client.files("curl", "8.23.0");
//   auto link = client.download_link("curl", "8.23.0", files->front().id);
//   auto got = client.download(*link, "data/var/pkg/curl.tar.gz", {.size = ..., .sha256 = ...});
//
// One libcurl handle per Client, kept between calls (one connection,
// kept alive). Every call answers at once with the data or an Error; the
// key goes only to the API (Authorization: Bearer), never to a download
// URL (pre-signed storage URLs refuse a second authorisation). Not for
// several threads at once.

#include "bindist/settings.h"
#include "bindist/types.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bindist {

// The settings file at path (a path from the root, as fs takes it)
Result<Settings> read_settings(std::string_view path);

// What a list of applications is limited to
struct ApplicationQuery {
	// only applications with every one of these tags (the service is
	// asked for the first, it matches any; the rest is checked here)
	std::vector<std::string> tags;
	std::string search;	// the service's search in names and descriptions
};

// What a download must be: its size and SHA-256 (empty: not checked)
struct Expected {
	std::optional<std::uint64_t> size;
	std::string sha256;
};

class Client {
public:
	explicit Client(Settings settings);
	~Client();
	Client(const Client &) = delete;
	Client &operator=(const Client &) = delete;

	// GET /v1/applications, every page
	Result<std::vector<Application>> applications(const ApplicationQuery &query);
	// GET /v1/applications/{id}
	Result<Application> application(std::string_view id);
	// GET /v1/applications/{id}/versions (with the channel Test: disabled ones too)
	Result<std::vector<Version>> versions(std::string_view application_id);
	// GET /v1/applications/{id}/versions/{version}/files, by their order
	Result<std::vector<VersionFile>> files(std::string_view application_id, std::string_view version);
	// GET /v1/downloads/url: where file_id of the version can be fetched
	// (empty file_id: the service's choice, its MAIN file)
	Result<DownloadLink> download_link(std::string_view application_id, std::string_view version,
		std::string_view file_id);
	// POST /v1/downloads/share: a link without a key, minutes long (the
	// service allows 1 to 1440)
	Result<ShareLink> share_link(std::string_view application_id, std::string_view version, std::string_view file_id,
		std::uint32_t minutes);

	// The file behind a URL (a DownloadLink's or a ShareLink's) written to
	// path (made anew), as it arrives, its size and SHA-256 checked against
	// expected (the link's own when expected leaves them out); a download
	// bigger than expected stops as soon as it is. A failed one leaves
	// nothing at path.
	Result<Downloaded> download(std::string_view url, std::string_view path, const Expected &expected);
	Result<Downloaded> download(const DownloadLink &link, std::string_view path, const Expected &expected = {});
	// The same into memory, for small files (manifests): at most max_bytes
	Result<std::string> fetch(const DownloadLink &link, std::uint64_t max_bytes, const Expected &expected = {});

	const Settings &settings() const { return settings_; }

private:
	struct Connection;
	Result<std::string> call(std::string_view method, std::string_view path_and_query, std::string_view body);

	Settings settings_;
	std::unique_ptr<Connection> connection_;
};

// An Error as one line ("service: NOT_FOUND: Application 'x' not found (HTTP 404)")
std::string describe(const Error &error);

} // namespace bindist
