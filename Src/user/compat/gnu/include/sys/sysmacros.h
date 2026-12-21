#pragma once
/* <sys/sysmacros.h> for programs: a device number from its major and minor
   numbers and back, as glibc has them (for the port libarchive: tar keeps
   them for device files). QOS has no device numbers of its own; dev_t is
   picolibc's 32 bits, so the numbers are Linux's old 32-bit encoding: the
   minor's low 8 bits, the major's 12, the minor's next 12. C and C++. */
#include <sys/types.h>

#define makedev(major, minor)                                                     \
	((dev_t)(((unsigned)(minor) & 0xFFu) | (((unsigned)(major) & 0xFFFu) << 8) | \
		 (((unsigned)(minor) & 0xFFF00u) << 12)))
#define major(device) ((unsigned)(((unsigned)(device) >> 8) & 0xFFFu))
#define minor(device) ((unsigned)(((unsigned)(device) & 0xFFu) | (((unsigned)(device) >> 12) & 0xFFF00u)))
