// What statfs tells a Linux program of a file system (see file_system_kinds.h)
#if defined(__x86_64__)

#include "detail/file_system_kinds.h"

#include "files.h"
#include "directories.h"
#include "framebuffer.h"
#include "../compat/posix/shared_memory.h"
#include "process.h"
#include "raw_keys.h"
#include "sockets.h"
#include "sound.h"
#include "translation.h"

#include "qos/modules/display.h"
#include "qos/modules/fs.h"
#include "qos/runtime/pages.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace linux_layer::files::detail {

KindOf kind_of(const fs::VolumeKind kind)
{
	using namespace std::literals;
	switch (kind) {
	case fs::VolumeKind::QOS: return {FILE_SYSTEM_QOS, "qos"sv, QOS_NAME_LENGTH};
	case fs::VolumeKind::FAT16:
	case fs::VolumeKind::FAT32: return {MSDOS_MAGIC, "msdos"sv, LONG_NAME_LENGTH};
	case fs::VolumeKind::MEMORY: return {TMPFS_MAGIC, "tmpfs"sv, LONG_NAME_LENGTH};
	case fs::VolumeKind::EXT4: return {EXT4_MAGIC, "ext4"sv, LONG_NAME_LENGTH};
	case fs::VolumeKind::PROGRAM: return {PROC_MAGIC, "proc"sv, LONG_NAME_LENGTH};
	default: return {TMPFS_MAGIC, "devtmpfs"sv, LONG_NAME_LENGTH};	// the devices
	}
}

// into for the volume place is on; ENOENT where there is none (libselinux
// asks for /sys/fs/selinux and /selinux: no line for it, as on Linux)
std::int32_t describe_file_system(const std::string &place, FileSystemStatus &into)
{
	fs::Space space{};
	std::string_view path{place};	// as fs takes it: from the root, without the leading /
	path.remove_prefix(std::min(path.find_first_not_of('/'), path.size()));
	if (!fs::space(path, space) || space.kind == fs::VolumeKind::EMPTY) {
		return -ENOENT;
	}
	const auto kind = kind_of(space.kind);
	into = FileSystemStatus{};
	into.type = kind.type;
	into.block_size = space.unit;
	into.fragment_size = space.unit;
	into.blocks = space.total;
	into.blocks_free = space.free;
	into.blocks_available = space.free;
	into.name_length = kind.name_length;
	return 0;
}

} // namespace linux_layer::files::detail

#endif
