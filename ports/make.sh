# GNU Make (https://www.gnu.org/software/make/, GPL 3): make as
# data/bin/make, a native QOS program on picolibc and libposix (not through
# bin/linux). Recipe lines run through $(SHELL), /bin/sh -c LINE (a line
# without the shell's special characters is started directly, found in
# $PATH), with posix_spawn (libposix's, on the system call RUN), and are
# waited for with waitpid. Docs/Make.md: using it, what works, the limits.
#
# The SHA-256 is the one in the release announcement (info-gnu, 2023-02-26),
# and the archive's signature (make-4.4.1.tar.gz.sig) checks with Paul D.
# Smith's key in GNU's keyring (gnu-keyring.gpg).
#
# Configured for cross-compiling with QOS's C compiler; off:
#   --disable-job-server  the job server waits for a token in read() on a
#                         pipe and counts on SIGCHLD (or SIGALRM, alarm) to
#                         break that wait when a job ends: QOS sends no
#                         signals, so it would wait for good. Without it,
#                         -jN still runs N jobs, counted by this make itself
#                         (a blocking waitpid when all are taken); only a
#                         make started by a recipe doesn't share them.
#   --disable-load        the directive 'load' (no dlopen)
#   --without-guile, --disable-nls
# -std=gnu17: make 4.4.1's gnulib (fnmatch.c) declares getenv () the old
# way, which C23 (gcc 16's default) reads as taking no arguments.
#
# ports/make/qos.patch: QOS gives a program its path from the root without
# the leading '/' as argv[0] ("data/bin/make"); make takes such a name as
# relative to the working directory for $(MAKE), so a recursive
# "$(MAKE) -C sub" looked for /data/mk/data/bin/make. It gets its '/'.
PORT_VERSION=4.4.1
PORT_URL=https://ftp.gnu.org/gnu/make/make-4.4.1.tar.gz
PORT_SHA256=dd16fb1d67bfab79a72f5e8390735c49e3e8e70b4945a15ab1f81ddb78658fb3
PORT_SOURCE=make-4.4.1
PORT_PROGRAMS="make:data/bin/make"

port_build_custom() {
	# the patch once (the sources stay unpacked between builds)
	if ! grep -q '__QOS__' "$PORT_SOURCE_DIR/src/main.c"; then
		patch -d "$PORT_SOURCE_DIR" -p1 < "$QOS_ROOT/ports/make/qos.patch" || return 1
	fi
	# configured once (again when this recipe changes); the program linked
	# anew each time, for the current libposix (make's Makefile doesn't know it)
	if [ ! -f Makefile ] || [ "$QOS_ROOT/ports/make.sh" -nt Makefile ]; then
		"$PORT_SOURCE_DIR/configure" --host="$QOS_ARCH-pc-elf" --disable-job-server --disable-load --without-guile \
			--disable-nls CC="$QOS_CC" CFLAGS="-Os -std=gnu17" || return 1
	fi
	rm -f make && make -j"$JOBS"
}
