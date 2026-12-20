// QOS: <sys/utsname.h> (picolibc has none): what system this is (libposix,
// Src/user/compat/posix/sockets/names.cpp): "QOS", the host name from etc/hostname,
// "i686" (or "x86_64" in the 64-bit image)
#ifndef QOS_SYS_UTSNAME_H
#define QOS_SYS_UTSNAME_H

#include <sys/cdefs.h>

_BEGIN_STD_C

#define _UTSNAME_LENGTH 65

struct utsname {
	char sysname[_UTSNAME_LENGTH];
	char nodename[_UTSNAME_LENGTH];
	char release[_UTSNAME_LENGTH];
	char version[_UTSNAME_LENGTH];
	char machine[_UTSNAME_LENGTH];
};

int uname(struct utsname *name);

_END_STD_C

#endif
