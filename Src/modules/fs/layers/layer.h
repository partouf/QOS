#pragma once
// What every layer of the module fs answers (Docs/FsLayers.md): the
// exports of fs for paths under a mount point, with the path relative to
// it ("" is the mount point itself) and the program whose mount it is. A
// layer keeps what it holds per program and drops it in forget().
// Results as the exports of the same name give them (qos/modules/fs.h).
#include "listed.h"
#include "qos/modules/fs.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fs::layers {

// A link in the middle of a path or at its end
struct LinkOnPath {
	std::size_t end;	// of its name, in the path
	std::string target;	// as written
};

class Layer {
public:
	virtual bool status(std::uint32_t program, std::string_view path, Listed &entry) = 0;
	virtual std::uint32_t read(std::uint32_t program, std::string_view path, std::uint64_t offset,
		std::span<char> buffer) = 0;
	virtual std::uint32_t write(std::uint32_t program, std::string_view path, std::uint64_t offset,
		std::span<const char> data) = 0;
	virtual bool create(std::uint32_t program, std::string_view path) = 0;
	// A new empty directory (fs::make_directory); a layer without
	// directories of its own refuses
	virtual bool make_directory(std::uint32_t program, std::string_view path) = 0;
	// Cut to size bytes (fs::truncate); a layer that stores nothing refuses
	virtual bool truncate(std::uint32_t program, std::string_view path, std::uint64_t size) = 0;
	virtual bool remove(std::uint32_t program, std::string_view path) = 0;
	// Both paths in this layer, for the same program
	virtual bool rename(std::uint32_t program, std::string_view from, std::string_view to) = 0;
	virtual bool entry(std::uint32_t program, std::string_view directory, std::uint32_t index, Listed &entry) = 0;
	// A link's target into out (fs::target); FAILED if path isn't a link
	virtual std::uint32_t target(std::uint32_t program, std::string_view path, std::span<char> out) = 0;
	// Its kind, size and free room as the program sees it (fs::space)
	virtual bool space(std::uint32_t program, Space &space) = 0;
	// A file's Entry::flags (fs::set_flags): a layer that keeps none
	// accepts only the flags the file has (same_flags)
	virtual bool set_flags(std::uint32_t program, std::string_view path, std::uint32_t flags) = 0;
	// fs::access, but for what the clearance decides: unless a layer keeps
	// modes, only running a file that isn't executable is refused
	virtual AccessResult access(std::uint32_t program, std::string_view path, std::uint32_t wanted);
	// Its mode and owner (fs::set_ownership), for the calling program: unless
	// a layer keeps them, NOT_KEPT
	virtual OwnershipResult set_ownership(std::string_view path, const Ownership &wanted);
	// The program mounts this layer: whether it can (the layer may make
	// what it holds for the program now)
	virtual bool attach(std::uint32_t program) = 0;
	// The program's mount of this layer is gone (unmounted, or it ended)
	virtual void forget(std::uint32_t program) = 0;
	// Whether it is a volume that keeps links of its own (links.h, "Links
	// on volumes"), read_links its file of them, whole (nullopt if it has
	// none yet)
	virtual bool keeps_links() const;

	virtual std::optional<std::string> read_links();
	// That file replaced by text: false if it can't be (a read-only
	// volume, full), or the layer keeps no links
	virtual bool write_links(std::string_view text);
	// For a file system that has links itself: the first one on path (at its
	// end only if is_last_too) for links to follow, and a new one for the
	// calling program (NOT_ON_VOLUME: it has none)
	virtual std::optional<LinkOnPath> link_on(std::string_view path, bool is_last_too);
	virtual LinkResult make_link(std::string_view path, std::string_view target);

protected:
	~Layer() = default;
};

// Clearance 9 (programs::CLEARANCE_LOWEST): what entry_named gives, so a layer's
// files are changeable by every program; the disk's entries set their own
constexpr std::uint32_t CLEARANCE_LOWEST_OF_LAYERS = 9;

// An entry for name
Listed entry_named(std::string_view name, Type type, std::uint64_t size);

// For layers that keep no flags: whether the file at path is a regular one
// with these flags already
bool same_flags(Layer &layer, std::uint32_t program, std::string_view path, std::uint32_t flags);

// Whether it may be run, or is a directory
bool is_executable(const Listed &entry);

// The last part of a path: "bin/ls" -> "ls", "ls" -> "ls" (QOS directories
// hang off the root only)
std::string_view name_of(std::string_view path);

} // namespace fs::layers
