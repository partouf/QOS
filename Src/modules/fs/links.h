#pragma once
// Links in the disk's path space (Docs/FsLayers.md, "Links"): a name on the
// QOS volume, where nothing is, for another path ("etc/ssl" for
// "data/etc/ssl"), the same for every program. Read from fs::LINKS_FILE at
// init and at fs::reload_links (the program ln writes the file, then asks);
// kept in one table under a lock of its own, replaced whole at a reload.
//
// fs follows a link in the middle of a path always ("etc/ssl/cert.pem" is
// "data/etc/ssl/cert.pem"), and at its end where the export acts on what the
// path leads to (read, write, a directory's entries, ...); fs::status and
// fs::target give the link itself. A link is only where the disk has nothing
// (it never hides a file) and its directory is one of the disk's, so links
// never lie inside other links; a program's mount point wins over a link of
// the same name. A target may be anywhere, also under a mount point, and
// need not exist.
#include "listed.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fs::links {

constexpr std::uint32_t PATH_LIMIT = 255;	// bytes of a link's path or target
constexpr std::uint32_t HOPS_LIMIT = 8;		// links followed for one path (as libposix's MAX_LINKS)

// Whether the last link on a path is followed too
enum class Last : std::uint8_t {
	FOLLOW,
	KEEP,
};

// path with its links followed, as the exports take it. Without a link on it
// (always while there are none: one check) it is path itself, not copied.
class Followed {
public:
	Followed(std::string_view path, Last last);
	Followed(const Followed &) = delete;
	Followed &operator=(const Followed &) = delete;

	std::string_view path() const;

private:
	std::optional<std::string> storage_;
	std::string_view path_;
};

// fs::LINKS_FILE read again: its links instead of the ones before; how many
// there are now. Lines that can't be a link are said (debug) and left out;
// without the file there are none.
std::uint32_t reload();

// The target of the link at path, as a path from the root ("/data/etc/ssl");
// nothing if path isn't one
std::optional<std::string> target(std::string_view path);

// The entry of the link at path, whose target is target (target() gave it)
Listed entry_of(std::string_view path, std::string_view target);

// The link with this index (from 0) in directory, as a directory entry;
// false past the last
bool entry(std::string_view directory, std::uint32_t index, Listed &entry);

} // namespace fs::links
