#!/bin/sh
# qos-driver.sh COMPILER SETUP OUTPUT ARGUMENTS...: QOS's compilers
# (tools/make_toolchain.sh): runs COMPILER with SETUP and ARGUMENTS, and on
# the link of a program adds what depends on the libraries on the line.
# SETUP is what makes the compiler QOS's, options separated by spaces:
# -specs=qos.specs for the build machine's gcc and g++ (i686-qos-gcc,
# i686-qos-g++: QOS's flags, headers and link), the target and its config
# file for a clang with LLVM's QOS target (i686-pc-qos-clang, -clang++). OUTPUT is the QOS build's Output/: its libraries
# and the sysroot's (OUTPUT/picolibc/usr/lib) are searched as the link
# does.
#
# The shared libraries' own libraries: what a library uses from the C
# library is bound to the program's at load (Docs/SharedLibraries.md), so
# it must be linked into the program; ld does that only for libraries it
# reads before picolibc, not for those it loads through DT_NEEDED at the
# end of the link (libcurl.so's libssl.so and libcrypto.so). So every
# library the shared libraries on the line need, at any depth and found in
# a library directory, goes after the program's own libraries, ahead of
# the system libraries (the specs' *lib), not --as-needed (ld would drop
# them, and their needs with them).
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
# a library directory, as a group ahead of the system libraries, so that
# their operator new and std::__throw_* functions are the ones linked (the
# runtime's are weak), and -fexceptions for the link-time optimisation;
# libstdc++_eh.a replaces libstdc++.a (libstdc++ without exceptions) if
# that is on the line. Others link as before: no unwinder, a new that ends
# the program.
#
# g++ and clang++ get -nostdlib++: g++ would add -lstdc++ to every link, and
# QOS programs have no libstdc++ unless they name it (the port libstdcxx,
# ./ports.sh libstdcxx); its headers are the compiler's.
set -e
compiler=$1
setup=$2
output=$3
shift 3
READELF=${READELF:-readelf}
NM=${NM:-nm}

case $compiler in
*++) set -- -nostdlib++ "$@" ;;
esac

# Only the link of a program gets more
is_link=1
has_input=0
for argument in "$@"; do
	case $argument in
	-c | -S | -E | -M | -MM | -fsyntax-only | -shared | -r | --version | -dump* | -print-*) is_link=0 ;;
	-*) ;;
	*) has_input=1 ;;
	esac
done
if [ $is_link = 0 ] || [ $has_input = 0 ]; then
	# shellcheck disable=SC2086
	exec "$compiler" $setup "$@"
fi

directories=""
libraries=""
is_directory_next=0
for argument in "$@"; do
	if [ $is_directory_next = 1 ]; then
		directories="$directories $argument"
		is_directory_next=0
		continue
	fi
	case $argument in
	-L) is_directory_next=1 ;;
	-L*) directories="$directories ${argument#-L}" ;;
	*.so) libraries="$libraries $argument" ;;
	esac
done
directories="$directories $output $output/picolibc/usr/lib"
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
		echo "qos-driver.sh: the program uses exceptions; they need the port libstdcxx (./ports.sh libstdcxx)" >&2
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

if [ -n "$exceptions" ]; then
	for argument in "$@"; do
		shift
		case $argument in
		*/libstdc++.a | -lstdc++) continue ;;
		esac
		set -- "$@" "$argument"
	done
	set -- "$@" -fexceptions
fi
if [ -n "$added" ]; then
	# shellcheck disable=SC2086
	set -- "$@" -Wl,--no-as-needed $added -Wl,--as-needed
fi
# shellcheck disable=SC2086
exec "$compiler" $setup "$@" $needs $exceptions
