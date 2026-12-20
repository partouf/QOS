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
	case fs::VolumeKind::PROGRAM: return {PROC_MAGIC, "proc"sv, LONG_NAME_LENGTH};
	default: return {TMPFS_MAGIC, "devtmpfs"sv, LONG_NAME_LENGTH};	// the devices
	}
}

// into for the volume place is on; the line on standard error says what
// was asked (asked) and the answer
std::int32_t describe_file_system(const std::string &place, const std::string_view asked, FileSystemStatus &into)
{
	fs::Space space{};
	if (!fs::space(place, space) || space.kind == fs::VolumeKind::EMPTY) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {} ({}): no such file system", asked, place);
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
	qos::runtime::println(qos::runtime::stream::err(), "linux: {} ({}): {}, {} of {} blocks of {} free", asked, place, kind.name,
		space.free, space.total, space.unit);
	return 0;
}

} // namespace linux_layer::files::detail

#endif
