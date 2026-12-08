#!/bin/sh
# qos-link.sh LINKER ARGUMENTS...: links a program (the toolchain's
# CMAKE_<LANG>_LINK_EXECUTABLE) with the shared libraries' own libraries
# added. What a library uses from the C library is bound to the program's
# at load (cmake/qos-toolchain.cmake), so it must be linked into the
# program; ld does that only for libraries it reads before picolibc, not
# for those it loads through DT_NEEDED at the end of the link (libcurl.so's
# libssl.so and libcrypto.so). So every library the shared libraries on
# the line need, at any depth and found in a -L directory, goes in front of
# the system libraries (the first --start-group), not --as-needed (ld would
# drop them, and their needs with them).
#
# What those libraries need from the program (their undefined symbols:
# fopen, stdout, ...) is named with -u as well. With link-time optimisation
# ld would otherwise find these needs only after the LTO plugin has decided
# what the program's code is and what it keeps, and the archive members
# pulled in for them late come in half (undefined stdout, std::string's
# own functions). Only strong undefined symbols: a weak reference
# (OpenSSL's getentropy) doesn't pull anything in, as without -u.
#
# Exceptions: a program whose objects or static libraries use them (built
# with -fexceptions: they refer to __gxx_personality_v0, __cxa_throw,
# _Unwind_Resume, ...) gets the port libstdcxx's libstdc++_eh.a (libstdc++
# with exceptions: the exception classes, a new that throws
# std::bad_alloc, std::terminate) and libgcc_eh.a (the unwinder), found in
# a -L directory, as a group ahead of the system libraries, so that their
# operator new and std::__throw_* functions are the ones linked (the
# runtime's are weak), and -fexceptions for the link-time optimisation;
# libstdc++_eh.a replaces libstdc++.a (libstdc++ without exceptions) if
# that is on the line. Others link as before: no unwinder, a new that ends
# the program.
set -e
linker=$1
shift
READELF=${READELF:-readelf}
NM=${NM:-nm}

directories=""
libraries=""
for argument in "$@"; do
	case $argument in
	-L*) directories="$directories ${argument#-L}" ;;
	*.so) libraries="$libraries $argument" ;;
	esac
done
for argument in "$@"; do
	case $argument in
	-l*)
		for directory in $directories; do
			if [ -f "$directory/lib${argument#-l}.so" ]; then
				libraries="$libraries $directory/lib${argument#-l}.so"
				break
			fi
		done
		;;
	esac
done

# needed_of LIBRARY: the names in its DT_NEEDED
needed_of() {
	"$READELF" -d "$1" | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p'
}

added=""
pending=$libraries
while [ -n "$pending" ]; do
	next=""
	for library in $pending; do
		for name in $(needed_of "$library"); do
			for directory in $directories; do
				candidate="$directory/$name"
				if [ -f "$candidate" ]; then
					case " $added " in
					*" $candidate "*) ;;
					*)
						added="$added $candidate"
						next="$next $candidate"
						;;
					esac
					break
				fi
			done
		done
	done
	pending=$next
done

# uses_exceptions: whether the program's own objects and static libraries
# need the exception runtime (not QOS's libraries: the runtime, libposix,
# picolibc, and libstdc++.a, whose own exception classes refer to it)
uses_exceptions() {
	for argument in "$@"; do
		case $argument in
		*/libqosrt.a | */libposix.a | */libc.a | */libgcc.a | */libstdc++.a) ;;
		*.o | *.obj | *.a)
			if "$NM" -u "$argument" 2> /dev/null \
				| grep -qE ' (__gxx_personality_v0|__cxa_throw|__cxa_rethrow|__cxa_begin_catch|_Unwind_Resume)$'; then
				return 0
			fi
			;;
		esac
	done
	return 1
}

exceptions=""
if uses_exceptions "$@"; then
	for name in libstdc++_eh.a libgcc_eh.a; do
		for directory in $directories; do
			if [ -f "$directory/$name" ]; then
				exceptions="$exceptions $directory/$name"
				break
			fi
		done
	done
	if [ -z "$exceptions" ]; then
		echo "qos-link.sh: the program uses exceptions; they need the port libstdcxx (./ports.sh libstdcxx)" >&2
	else
		exceptions="-Wl,--start-group$exceptions -Wl,--end-group"
	fi
fi

# needs_of LIBRARY: its strong undefined symbols, as -Wl,-u,NAME
needs_of() {
	"$NM" -D --undefined-only "$1" 2> /dev/null | awk '$1 == "U" { printf " -Wl,-u,%s", $2 }'
}

needs=""
for library in $libraries $added; do
	needs="$needs$(needs_of "$library")"
done

if [ -z "$added" ] && [ -z "$exceptions" ] && [ -z "$needs" ]; then
	exec "$linker" "$@"
fi
is_inserted=0
for argument in "$@"; do
	shift
	if [ $is_inserted = 0 ] && [ "$argument" = -Wl,--start-group ]; then
		if [ -n "$added" ]; then
			# shellcheck disable=SC2086
			set -- "$@" -Wl,--no-as-needed $added -Wl,--as-needed
		fi
		# shellcheck disable=SC2086
		set -- "$@" $needs
		# shellcheck disable=SC2086
		set -- "$@" $exceptions
		is_inserted=1
	fi
	if [ -n "$exceptions" ]; then
		case $argument in
		*/libstdc++.a | -lstdc++) continue ;;
		esac
	fi
	set -- "$@" "$argument"
done
if [ -n "$exceptions" ]; then
	set -- "$@" -fexceptions
fi
exec "$linker" "$@"
