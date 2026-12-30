// Between Linux's numbers (i386) and those of QOS's C library
#include "translation.h"

#include <cerrno>
#include <fcntl.h>

namespace linux_layer::translation::detail {

constexpr std::int32_t LAST_COMMON_ERROR = 34;	// ERANGE: up to there every Unix has the same numbers

// Linux's flags that have another value here (O_RDONLY to O_RDWR, O_CREAT,
// O_TRUNC and O_APPEND don't)
constexpr std::uint32_t LINUX_O_EXCL = 0x80;
constexpr std::uint32_t LINUX_O_NONBLOCK = 0x800;
constexpr std::uint32_t LINUX_O_DIRECTORY = 0x10000;
constexpr std::uint32_t LINUX_O_NOFOLLOW = 0x20000;
constexpr std::uint32_t LINUX_O_CLOEXEC = 0x80000;
constexpr std::uint32_t LINUX_O_PATH = 0x200000;

constexpr std::uint32_t LINUX_AT_FDCWD = 0xFFFFFF9C;	// -100
constexpr std::uint32_t LINUX_AT_SYMLINK_NOFOLLOW = 0x100;
constexpr std::uint32_t LINUX_AT_EMPTY_PATH = 0x1000;

} // namespace linux_layer::translation::detail

namespace linux_layer::translation {

std::int32_t linux_error(const int error)
{
	if (error <= detail::LAST_COMMON_ERROR) {
		return error;
	}
	switch (error) {
	case ENOMSG: return 42;
	case EIDRM: return 43;
	case ECHRNG: return 44;
	case EL2NSYNC: return 45;
	case EL3HLT: return 46;
	case EL3RST: return 47;
	case ELNRNG: return 48;
	case EUNATCH: return 49;
	case ENOCSI: return 50;
	case EL2HLT: return 51;
	case EDEADLK: return 35;
	case ENOLCK: return 37;
	case EBADE: return 52;
	case EBADR: return 53;
	case EXFULL: return 54;
	case ENOANO: return 55;
	case EBADRQC: return 56;
	case EBADSLT: return 57;
	case EDEADLOCK: return 35;
	case EBFONT: return 59;
	case ENOSTR: return 60;
	case ENODATA: return 61;
	case ETIME: return 62;
	case ENOSR: return 63;
	case ENONET: return 64;
	case ENOPKG: return 65;
	case EREMOTE: return 66;
	case ENOLINK: return 67;
	case EADV: return 68;
	case ESRMNT: return 69;
	case ECOMM: return 70;
	case EPROTO: return 71;
	case EMULTIHOP: return 72;
	case EDOTDOT: return 73;
	case EBADMSG: return 74;
	case ENOTUNIQ: return 76;
	case EBADFD: return 77;
	case EREMCHG: return 78;
	case ELIBACC: return 79;
	case ELIBBAD: return 80;
	case ELIBSCN: return 81;
	case ELIBMAX: return 82;
	case ELIBEXEC: return 83;
	case ENOSYS: return 38;
	case ENOTEMPTY: return 39;
	case ENAMETOOLONG: return 36;
	case ELOOP: return 40;
	case EOPNOTSUPP: return 95;
	case EPFNOSUPPORT: return 96;
	case ECONNRESET: return 104;
	case ENOBUFS: return 105;
	case EAFNOSUPPORT: return 97;
	case EPROTOTYPE: return 91;
	case ENOTSOCK: return 88;
	case ENOPROTOOPT: return 92;
	case ESHUTDOWN: return 108;
	case ECONNREFUSED: return 111;
	case EADDRINUSE: return 98;
	case ECONNABORTED: return 103;
	case ENETUNREACH: return 101;
	case ENETDOWN: return 100;
	case ETIMEDOUT: return 110;
	case EHOSTDOWN: return 112;
	case EHOSTUNREACH: return 113;
	case EINPROGRESS: return 115;
	case EALREADY: return 114;
	case EDESTADDRREQ: return 89;
	case EMSGSIZE: return 90;
	case EPROTONOSUPPORT: return 93;
	case ESOCKTNOSUPPORT: return 94;
	case EADDRNOTAVAIL: return 99;
	case ENETRESET: return 102;
	case EISCONN: return 106;
	case ENOTCONN: return 107;
	case ETOOMANYREFS: return 109;
	case EUSERS: return 87;
	case EDQUOT: return 122;
	case ESTALE: return 116;
	case ENOTSUP: return 95;
	case ENOMEDIUM: return 123;
	case EILSEQ: return 84;
	case EOVERFLOW: return 75;
	case ECANCELED: return 125;
	case ENOTRECOVERABLE: return 131;
	case EOWNERDEAD: return 130;
	case ESTRPIPE: return 86;
	case EHWPOISON: return 133;
	case EISNAM: return 120;
	case EKEYEXPIRED: return 127;
	case EKEYREJECTED: return 129;
	case EKEYREVOKED: return 128;
	default: return EIO;
	}
}

std::int32_t result_of(const std::int32_t returned)
{
	return returned != -1 ? returned : -linux_error(errno);
}

bool is_only_path(const std::uint32_t linux_flags)
{
	return (linux_flags & detail::LINUX_O_PATH) != 0;
}

int open_flags(const std::uint32_t linux_flags)
{
	int flags = static_cast<int>(linux_flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND));
	flags |= (linux_flags & detail::LINUX_O_EXCL) != 0 ? O_EXCL : 0;
	flags |= (linux_flags & detail::LINUX_O_NONBLOCK) != 0 ? O_NONBLOCK : 0;
	flags |= (linux_flags & detail::LINUX_O_DIRECTORY) != 0 ? O_DIRECTORY : 0;
	flags |= (linux_flags & detail::LINUX_O_NOFOLLOW) != 0 ? O_NOFOLLOW : 0;
	flags |= (linux_flags & detail::LINUX_O_CLOEXEC) != 0 ? O_CLOEXEC : 0;
	return flags;
}

std::uint32_t linux_open_flags(const int flags)
{
	return static_cast<std::uint32_t>(flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND))
		| ((flags & O_NONBLOCK) != 0 ? detail::LINUX_O_NONBLOCK : 0);
}
static_assert(O_RDONLY == 0 && O_WRONLY == 1 && O_RDWR == 2 && O_CREAT == 0x40 && O_TRUNC == 0x200 && O_APPEND == 0x400,
	"as Linux's");

int directory(const std::uint32_t linux_descriptor)
{
	return linux_descriptor == detail::LINUX_AT_FDCWD ? AT_FDCWD : static_cast<int>(linux_descriptor);
}

int at_flags(const std::uint32_t linux_flags)
{
	return ((linux_flags & detail::LINUX_AT_SYMLINK_NOFOLLOW) != 0 ? AT_SYMLINK_NOFOLLOW : 0)
		| ((linux_flags & detail::LINUX_AT_EMPTY_PATH) != 0 ? AT_EMPTY_PATH : 0);
}

bool clock(const std::uint32_t linux_clock, clockid_t &clock)
{
	switch (linux_clock) {
	case 0:	// CLOCK_REALTIME
	case 5:	// CLOCK_REALTIME_COARSE
		clock = CLOCK_REALTIME;
		return true;
	case 1:	// CLOCK_MONOTONIC
	case 4:	// CLOCK_MONOTONIC_RAW
	case 6:	// CLOCK_MONOTONIC_COARSE
	case 7:	// CLOCK_BOOTTIME: QOS doesn't sleep
		clock = CLOCK_MONOTONIC;
		return true;
	default:
		return false;
	}
}

} // namespace linux_layer::translation
