#pragma once

// What the BinDist API (https://docs.bindist.eu/api/overview.html) answers,
// as the client library gives it to its callers (Docs/Packages.md), and
// its errors. Plain C++: no QOS header, so that the host tests use it too.

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace bindist {

enum class ErrorKind : std::uint8_t {
	SETTINGS,	// no URL, no key, an unreadable settings file
	NETWORK,	// libcurl couldn't connect, send or receive
	SERVICE,	// the service answered with an error (Error::code, http_status)
	RESPONSE,	// an answer that isn't what the API documents
	FILE,		// a local file couldn't be made, written or read
	SIZE,		// a download's size isn't what was expected
	CHECKSUM,	// a download's SHA-256 isn't what was expected
};

struct Error {
	Error(ErrorKind kind, std::string message, long http_status = 0, std::string code = {});

	ErrorKind kind;
	std::string message;
	long http_status;	// SERVICE: the HTTP status; 0 otherwise
	std::string code;	// SERVICE: the API's code ("NOT_FOUND", "UNAUTHORIZED", ...)
};

template <typename T>
using Result = std::expected<T, Error>;

// An application: a package (one application per package)
struct Application {
	std::string id;
	std::string name;
	std::string description;
	bool is_active = true;
	std::vector<std::string> tags;
	std::string latest_version;	// empty when the service doesn't say
	std::string created_at;
	std::string updated_at;
};

// A version of an application
struct Version {
	std::string id;		// versionId
	std::string application_id;
	std::string version;
	std::string release_notes;
	bool is_active = true;
	bool is_enabled = true;	// false: withdrawn (only seen with the channel Test)
	std::uint64_t file_size = 0;
	std::uint64_t download_count = 0;
	std::string sha256;	// lowercase hex; empty when not given
	std::string created_at;
	std::string updated_at;
};

enum class FileType : std::uint8_t {
	MAIN,
	DEPENDENCY,
	CONFIGURATION,
	DOCUMENTATION,
	OTHER,		// a type this client doesn't know
};

// One file of a version
struct VersionFile {
	std::string id;		// fileId
	std::string name;	// fileName: what a client goes by (large uploads may lose the type)
	FileType type = FileType::OTHER;
	std::uint64_t size = 0;
	std::string sha256;	// lowercase hex, the service's "sha256:" taken off; empty if none
	std::uint32_t order = 0;
	std::string description;
};

// Where a file can be fetched, for 30 minutes: a pre-signed storage URL,
// fetched without the API key
struct DownloadLink {
	std::string download_id;
	std::string url;
	std::string expires_at;
	std::string file_name;
	std::uint64_t file_size = 0;
	std::string sha256;	// lowercase hex; empty if none
};

// A link anyone may fetch without a key, until it expires (24 hours at most)
struct ShareLink {
	std::string url;
	std::string token;
	std::string expires_at;
};

// One page of the application list, and where the next one starts: the
// documented cursor, or the page number of the open-source server
struct ApplicationPage {
	std::vector<Application> applications;
	std::optional<std::string> next_cursor;
	std::optional<std::uint32_t> next_page;
};

// A file fetched to the disk, as it arrived
struct Downloaded {
	std::uint64_t size = 0;
	std::string sha256;
};

} // namespace bindist
