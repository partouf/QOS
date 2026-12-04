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
		// Owned by the file system (QosFs: first block, number of blocks)
		std::uint32_t location = 0;
		std::uint32_t length = 0;
	};

	// Find a file by path: "name" or "directory/name"
	virtual bool open(std::string_view path, File &file) = 0;

	// Read the whole file (file.size bytes) into buffer
	virtual bool read(const File &file, void *buffer) = 0;

protected:
	~FileSystem() = default;
};

} // namespace qos::storage
