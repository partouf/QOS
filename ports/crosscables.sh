# Crosscables (https://github.com/partouf/crosscables): C++ libraries of
# 2008-2011 and later, as static libraries with their headers:
# libGroundfloor.a (strings, containers, threads, files, logging;
# <Groundfloor/...>), libJumpropes.a (sockets, a threaded server, URIs, an
# HTTP client; <Jumpropes/...>) and libJumpknots.a (TLS client and server
# sockets on OpenSSL; <Jumpknots/...>). Not MySQLBooks (MySQL's C API) or
# Chalkboard (GTK).
#
# Needs the libstdcxx port (it throws: -fexceptions, which a program using
# it needs too) and, for Jumpknots, openssl. Threads are pthreads: a program
# links libpthread (Threads::Threads), and Jumpropes and Jumpknots need
# netsockets (sockets) and Jumpknots crypto and ssl.
#
# ports/crosscables/qos.patch: QOS is a POSIX system to Groundfloor
# (GF_OS_LINUX, and GF_OS_QOS), Jumpropes leaves out <ifaddrs.h> and
# <linux/if_link.h> (included, never used), Jumpknots is built
# (BUILD_JUMPKNOTS) and, as OpenSSL here has no socket code
# (OPENSSL_NO_SOCK), gives OpenSSL the socket as a file descriptor BIO
# instead of SSL_set_fd, and skips ENGINE_cleanup (OPENSSL_NO_ENGINE).
# Since fd9a9d0 upstream has Jumpknots' fix for TLS 1.3, found here
# (github.com/partouf/Crosscables/pull/7: receive took SSL_ERROR_WANT_READ
# for a broken connection).
PORT_VERSION=fd9a9d0
PORT_URL=https://github.com/partouf/crosscables/archive/fd9a9d0ffd8903917f2f05a4e4f21795c20ff7e0.tar.gz
PORT_SHA256=1c01b26d10494c6c9df684fa9e4efc46008814f6b6eaea0f44e74d3ca0a947fa
PORT_SOURCE=Crosscables-fd9a9d0ffd8903917f2f05a4e4f21795c20ff7e0

port_build_custom() {
	# the patch once (the sources stay unpacked between builds)
	if ! grep -q GF_OS_QOS "$PORT_SOURCE_DIR/Groundfloor/Atoms/Defines.h"; then
		patch -d "$PORT_SOURCE_DIR" -p1 < "$QOS_ROOT/ports/crosscables/qos.patch" || return 1
	fi
	"${CMAKE:-cmake}" -S "$PORT_SOURCE_DIR" -B . -G Ninja -DCMAKE_TOOLCHAIN_FILE="$QOS_ROOT/cmake/qos-toolchain.cmake" \
		-DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PORT_PREFIX" -DCMAKE_CXX_FLAGS=-fexceptions \
		-DBUILD_TESTING=OFF -DBUILD_JUMPKNOTS=ON \
		&& "${CMAKE:-cmake}" --build . \
		&& "${CMAKE:-cmake}" --install . \
		&& mkdir -p "$PORT_PREFIX/include/Jumpknots" \
		&& cp Jumpknots/libJumpknots.a "$PORT_PREFIX/lib/" \
		&& cp "$PORT_SOURCE_DIR"/Jumpknots/*.h "$PORT_PREFIX/include/Jumpknots/"	# no install rule of its own
}
