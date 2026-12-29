#pragma once

// A file system on top of a BlockDevice.
//
//   qos::storage::QosFs fs{disk};
//   qos::storage::FileSystem::File file;
//   if (fs.open("bin/name", file)) fs.read(file, buffer);
//
// The first implementation is qos::storage::QosFs (the QOS format, qos/storage/qos_fs.h);
// other formats can implement the same interface. There is no delete
// through this interface, so it has no virtual destructor.

#include <cstdint>
#include <string_view>

namespace qos::storage {

class FileSystem {
public:
	struct File {
		std::uint32_t size = 0;		// bytes
		bool executable = false;	// a program that may be run
		bool core = false;		// a core file: never written, removed or renamed
		bool module = false;		// a ring 0 module QKernel may load
		std::uint8_t clearance = 0;		// its owning clearance (QosFs: qos/storage/fs.h)
		// Owned by the file system (QosFs: its first block, files being
		// contiguous)
		std::uint32_t first_block = 0;
	};

	// Find a file by path: "name" or "directory/name"
	virtual bool open(std::string_view path, File &file) = 0;

	// Read the whole file (file.size bytes) into buffer
	virtual bool read(const File &file, void *buffer) = 0;

protected:
	~FileSystem() = default;
};

} // namespace qos::storage
