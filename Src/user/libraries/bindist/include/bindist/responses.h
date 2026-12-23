#pragma once

// The API's answers read from their JSON text (sajson): the envelope
// {"success", "data", "error", "meta"} and each call's data. Pure: no
// network, no files, so the host tests check it against the documented
// answers and those of the open-source server. Where the two differ, both
// are read:
//
// - pagination: data.pagination {hasMore, nextCursor} (the documentation)
//   or meta.pagination {page, hasNext} (the server's source);
// - a download link: data.downloadUrl (the documentation) or data.url;
// - checksums: "sha256:HEX" (the documentation) or HEX alone.
//
// Each function takes its text by value: sajson parses in place.

#include "bindist/types.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bindist::responses {

// GET /v1/applications: one page; page is the number this one was asked as
// (for the next page number of the server that counts pages)
Result<ApplicationPage> applications(std::string text, std::uint32_t page);

// GET /v1/applications/{id}
Result<Application> application(std::string text);

// GET /v1/applications/{id}/versions
Result<std::vector<Version>> versions(std::string text);

// GET /v1/applications/{id}/versions/{version}/files
Result<std::vector<VersionFile>> files(std::string text);

// GET /v1/downloads/url
Result<DownloadLink> download_link(std::string text);

// POST /v1/downloads/share
Result<ShareLink> share_link(std::string text);

// An answer with an HTTP status of 400 or more as an Error (SERVICE, with
// the envelope's code and message when it has them)
Error service_error(std::string text, long http_status);

// "sha256:HEX" or "HEX" as lowercase HEX; empty for anything else
std::string sha256_of(std::string_view checksum);

// The FileType a "fileType" names
FileType file_type_of(std::string_view name);

} // namespace bindist::responses
