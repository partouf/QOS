# OpenSSL (https://openssl-library.org): libcrypto and libssl, static and
# shared (lib/libcrypto.so, lib/libssl.so on the images).
# Built with its own Configure and make, for the target qos-i686 of
# ports/openssl.conf (the compiler, QOS's flags, picolibc's sysroot).
# Without what QOS doesn't have: threads, dynamically loaded modules
# (providers are built in), sockets, async, kernel TLS, engines, the
# console UI and secure memory; no apps, tests or documentation; no
# assembly yet. Random numbers: its seeding tries getentropy (a weak
# reference: there if the program links it, libposix's entropy.cpp), else
# /dev/urandom; both come from QKernel's module randomness
# (Docs/Random.md), on any machine. Programs: find_package(OpenSSL),
# OpenSSL::Crypto / OpenSSL::SSL (the shared libraries; static with
# OPENSSL_USE_STATIC_LIBS).
PORT_VERSION=3.6.5
PORT_URL=https://github.com/openssl/openssl/releases/download/openssl-3.6.5/openssl-3.6.5.tar.gz
PORT_SHA256=a2157c2830efdec3788939b00c9b0638306d3f0bbb76dc4832ee503bb397df98
PORT_SOURCE=openssl-3.6.5
PORT_LIBRARIES="libcrypto.so libssl.so"

port_build_custom() {
	QOS_LIBGCC=$("$QOS_GCC" $QOS_WIDTH_FLAGS -print-libgcc-file-name)
	export QOS_LIBGCC
	perl "$PORT_SOURCE_DIR/Configure" --config="$QOS_ROOT/ports/openssl.conf" "qos-$QOS_ARCH" \
		no-asm no-threads no-dso no-module no-sock no-async no-afalgeng no-ktls no-engine \
		no-ui-console no-secure-memory no-tests no-apps no-docs $CPU_FLAGS \
		--prefix="$PORT_PREFIX" --libdir=lib --openssldir=/etc/ssl \
		&& make -j"$JOBS" build_libs && make install_dev
}
