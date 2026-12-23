#pragma once
// What a FAT volume (fat16.h, fat32.h) remembers between calls, so a file
// read or written a piece at a time (a program's stdio buffer, a line it
// flushes) doesn't cost a walk from the start each time:
//   - ChainPositions: where cluster chains were followed to (the file's
//     first cluster, an index in its chain, the cluster there); a read or
//     write goes on from the nearest one at or before where it starts
//     instead of from the file's first cluster (with small clusters, a
//     FAT entry per cluster: quadratic in a file's size otherwise)
//   - Lookups: the latest paths looked up and what they named (the entry
//     and where it is); a write's new size and first cluster are put into
//     them, anything that changes a directory forgets them all
//   - ListPositions: where listings of directories got to (the entry at an
//     index and the place in the directory after it); fs::entry asks for
//     one index at a time, and goes on from there instead of from the
//     directory's start (quadratic in a directory's size otherwise). They
//     hold while Lookups' generation does: anything that changes a
//     directory starts a new one.
//   - LookupPlaces: where the latest lookup in a directory found its name;
//     the next one there starts after it (and goes round to the start), so
//     names looked up in the order they are in (a checkout, reading or
//     removing every file) cost a few slots each, not a scan from the
//     start. Entries never move and removing one only marks its slots
//     deleted, so a place stays good until a new entry is written into
//     the directory (it may lie across the place) or the directory is
//     removed (its cluster may name another one later): then that
//     directory's place is forgotten.
// Both are filled by readers (who hold no lock) and the writer; each has a
// lock of its own, held only to copy in or out, and a generation: what a
// caller looked up or walked before a change finished is not kept after it
// (forget_all and update_entry start a new one; a remember made with an
// older one is dropped).
#include "fat/fat_entries.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <string_view>

namespace fs::fat {

class ChainPositions {
public:
	// The generation now: pass it to remember()
	std::uint32_t generation() const;

	// The nearest known position at or before index of the chain that
	// starts at first: at_index and at_cluster (index 0 and first itself
	// if none is known)
	void nearest(std::uint32_t first, std::uint32_t index, std::uint32_t &at_index, std::uint32_t &at_cluster);

	// Cluster index of the chain from first is cluster, found in
	// generation (nothing kept if it changed meanwhile)
	void remember(std::uint32_t first, std::uint32_t index, std::uint32_t cluster, std::uint32_t generation);

	// Clusters were freed: they may belong to another chain later
	void forget_all();

	// Follow the chain from first to cluster index: from the nearest known
	// position, a step at a time with next(cluster, next_cluster) (false
	// when the device fails or cluster isn't one of the volume's data
	// clusters), and remember where it got to. False if a step fails.
	template <typename Next>
	bool follow(std::uint32_t first, std::uint32_t index, std::uint32_t &cluster, Next next)
	{
		const auto started = generation();
		std::uint32_t at = 0;
		nearest(first, index, at, cluster);
		for (; at < index; ++at) {
			std::uint32_t following;
			if (!next(cluster, following)) {
				return false;
			}
			cluster = following;
		}
		remember(first, index, cluster, started);
		return true;
	}

private:
	struct Position {
		std::uint32_t first;	// 0: unused
		std::uint32_t index;
		std::uint32_t cluster;
	};
	static constexpr std::uint32_t POSITIONS = 8;

	mutable qos::SpinLock lock_;
	Position positions_[POSITIONS] = {};
	std::uint32_t next_ = 0;	// the one to replace next (round robin)
	std::uint32_t generation_ = 0;
};

// A place in a directory: what its cursor (fat16.cpp, fat32.cpp) needs to
// go on from there
struct ListPlace {
	std::uint32_t cluster;		// the cluster slot is in (FAT16: or its fixed root)
	std::uint32_t slot;		// the next slot to read, in cluster
	std::uint32_t clusters_walked;	// from the directory's start (a loop's limit)
};

// Whether a is before b in the same directory
bool is_before(const ListPlace &a, const ListPlace &b);

class LookupPlaces {
public:
	// The generation now: pass it to remember()
	std::uint32_t generation() const;

	// Where the latest lookup in directory found its name (the place after
	// it); false if none is known
	bool find(std::uint32_t directory, ListPlace &place) const;

	// A lookup in directory found its name just before place, begun in
	// generation (nothing kept if a forget came meanwhile)
	void remember(std::uint32_t directory, const ListPlace &place, std::uint32_t generation);

	// directory gets a new entry, or is removed
	void forget(std::uint32_t directory);

private:
	struct Position {
		bool is_used;
		std::uint32_t directory;
		ListPlace place;
	};
	static constexpr std::uint32_t POSITIONS = 8;

	mutable qos::SpinLock lock_;
	Position positions_[POSITIONS] = {};
	std::uint32_t next_ = 0;	// the one to replace next (round robin)
	std::uint32_t generation_ = 0;
};

class ListPositions {
public:
	// The nearest known place before index in directory's listing, found
	// in generation (Lookups::generation now): true, with passed the
	// entries before place (the next one read there is entry passed);
	// false if none is known
	bool nearest(std::uint32_t directory, std::uint32_t index, std::uint32_t generation, std::uint32_t &passed,
		ListPlace &place) const;

	// The entry at index of directory was found, and place is the one after
	// it, in generation (Lookups::generation before the walk)
	void remember(std::uint32_t directory, std::uint32_t index, const ListPlace &place, std::uint32_t generation);

private:
	struct Position {
		bool is_used;
		std::uint32_t directory;
		std::uint32_t index;
		std::uint32_t generation;
		ListPlace place;
	};
	static constexpr std::uint32_t POSITIONS = 8;

	mutable qos::SpinLock lock_;
	Position positions_[POSITIONS] = {};
	std::uint32_t next_ = 0;	// the one to replace next (round robin)
};

class Lookups {
public:
	static constexpr std::uint32_t MAX_PATH = 128;	// longer ones aren't kept

	std::uint32_t generation() const;

	// What path named when it was last looked up; false if it isn't known
	bool find(std::string_view path, Found &found) const;

	// path names found, looked up in generation (nothing kept if it changed
	// meanwhile)
	void remember(std::string_view path, const Found &found, std::uint32_t generation);

	// The entry at sector and offset is now entry (a write, a truncate: its
	// size, first cluster and times): put into what is kept
	void update_entry(std::uint32_t sector, std::uint32_t offset, const DirEntry &entry, std::uint32_t first_cluster);

	// A directory changed (an entry made, deleted, renamed or rewritten)
	void forget_all();

	// forget_all() when it goes out of scope: declared after the write lock
	// is taken, in what changes a directory, so it runs once the change is
	// done (whichever way the function returns), before the lock is let go
	class ForgetAtEnd {
	public:
		explicit ForgetAtEnd(Lookups &lookups);
		~ForgetAtEnd();
		ForgetAtEnd(const ForgetAtEnd &) = delete;
		ForgetAtEnd &operator=(const ForgetAtEnd &) = delete;

	private:
		Lookups &lookups_;
	};

private:
	struct Entry {
		char path[MAX_PATH];
		std::uint32_t path_length;	// 0: unused
		Found found;
	};
	static constexpr std::uint32_t ENTRIES = 8;

	mutable qos::SpinLock lock_;
	Entry entries_[ENTRIES] = {};
	std::uint32_t next_ = 0;
	std::uint32_t generation_ = 0;
};

} // namespace fs::fat
