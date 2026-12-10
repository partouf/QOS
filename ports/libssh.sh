# libssh (https://www.libssh.org): the SSH protocol, client and server, as
# a static library, usr/lib/libssh.a (find_library(ssh), #include
# <libssh/libssh.h> with LIBSSH_STATIC defined), for sbin/sshd
# (Src/user/sshd). Crypto from the openssl port and compression from the
# zlib port: build both first; a program that links it also links crypto
# and z. Static, because QOS has no thread-local storage: libssh keeps its
# log settings in __thread variables, which a shared library reaches
# through ___tls_get_addr; here they are plain variables (QOS programs
# have one thread). No GSSAPI, PCAP, examples or tests.
#
# QOS's CMake checks only compile (cmake/qos-toolchain.cmake), so every
# function check says yes; the ones that are wrong here are set by hand:
# memset_explicit (C23: picolibc hides it from libssh's gnu99),
# FIPS_mode (gone in OpenSSL 3) and glob (picolibc has none).
#
# What the client side reaches for and QOS lacks (fork for ProxyCommand
# and "Match exec", threads for ProxyJump, getpwuid_r for ~/.ssh) fails
# when used; the server side needs none of it.
PORT_VERSION=0.12.2
PORT_URL=https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz
PORT_SHA256=49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f
PORT_SOURCE=libssh-0.12.2
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DWITH_SERVER=ON -DWITH_SFTP=ON -DWITH_ZLIB=ON -DWITH_GSSAPI=OFF
	-DWITH_PCAP=OFF -DWITH_EXAMPLES=OFF -DWITH_NACL=OFF -DWITH_SYMBOL_VERSIONING=OFF -DWITH_DEBUG_CALLTRACE=OFF
	-DUNIT_TESTING=OFF -DCLIENT_TESTING=OFF -DSERVER_TESTING=OFF
	-DHAVE_MEMSET_EXPLICIT=0 -DHAVE_OPENSSL_FIPS_MODE=0 -DHAVE_GLOB=0 -DHAVE_GLOB_GL_FLAGS_MEMBER=0
	-DHAVE_GCC_THREAD_LOCAL_STORAGE=0"
PORT_TARGETS="ssh"
PORT_LIBRARIES=""
