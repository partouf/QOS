// The Linux system calls for files. Each takes the registers as Linux has
// them and returns what Linux returns (minus an error number). A pointer
// that leads nowhere faults, as it would in the program itself: no EFAULT.
#pragma once

#include <cstdint>

namespace linux_layer::files {

// The program's own path, which /proc/self/exe names (not bin/linux)
void set_program(const char *path);

std::int32_t open_at(std::uint32_t directory, const char *path, std::uint32_t flags, std::uint32_t mode);
std::int32_t read_from(std::uint32_t descriptor, void *into, std::uint32_t size);
std::int32_t close_one(std::uint32_t descriptor);
std::int32_t seek(std::uint32_t descriptor, std::int32_t offset, std::uint32_t whence);
std::int32_t seek_far(std::uint32_t descriptor, std::uint32_t offset_high, std::uint32_t offset_low, std::int64_t *result,
	std::uint32_t whence);	// _llseek
std::int32_t read_link_at(std::uint32_t directory, const char *path, char *into, std::uint32_t size);
std::int32_t access_at(std::uint32_t directory, const char *path, std::uint32_t mode);
std::int32_t working_directory(char *into, std::uint32_t size);	// getcwd
std::int32_t change_directory(const char *path);
std::int32_t change_directory(std::uint32_t descriptor);	// fchdir
std::int32_t device_control(std::uint32_t descriptor, std::uint32_t request, void *argument);	// ioctl

// Linux's struct statx; only what QOS knows is filled in, and said so in mask
struct Statx {
	std::uint32_t mask, block_size;
	std::uint64_t attributes;
	std::uint32_t links, user, group;
	std::uint16_t mode, reserved_1;
	std::uint64_t inode, size, blocks, attributes_mask;
	struct Time {
		std::int64_t seconds;
		std::uint32_t nanoseconds;
		std::int32_t reserved;
	} accessed, born, changed, modified;
	std::uint32_t device_major, device_minor, on_device_major, on_device_minor;
	std::uint64_t rest[14];
};
static_assert(sizeof(Statx) == 256);
std::int32_t status_at(std::uint32_t directory, const char *path, std::uint32_t flags, Statx &into);

} // namespace linux_layer::files
