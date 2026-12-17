# PCRE2 (https://github.com/PCRE2Project/pcre2, BSD): Perl-compatible
# regular expressions, the 8-bit library with UTF-8 and Unicode properties,
# as static libraries: libpcre2-8.a and the POSIX wrapper libpcre2-posix.a
# (<pcre2.h> with PCRE2_CODE_UNIT_WIDTH 8 and PCRE2_STATIC, <pcre2posix.h>;
# find_package(PCRE2) or -lpcre2-8). Static: libpcre2-8.so is longer than
# QOS's 12 characters. No JIT (it writes code into memory and runs it: QOS
# programs have no writable code pages), no libbz2 or readline; pcre2grep
# reads .gz files through the zlib port (build it first).
#
# Programs on the test disk: data/test/pcre2test and data/bin/pcre2grep
# (bin/ is full). PCRE2's test data goes to data/test/pcre2 with a script
# that runs pcre2test on every test there: sh data/test/pcre2/runtests.sh
# writes outN next to testinputN (expected: testoutputN, or the -8 and
# -8-2 variants for this configuration).
PORT_VERSION=10.49
PORT_URL=https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.49/pcre2-10.49.tar.gz
PORT_SHA256=929f0b20e62879252a15886b06c89f1edef61a363cbd5826fb041080a5e557ae
PORT_SOURCE=pcre2-10.49
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DPCRE2_SUPPORT_JIT=OFF -DPCRE2_SUPPORT_LIBBZ2=OFF
	-DPCRE2_SUPPORT_LIBREADLINE=OFF -DPCRE2_SUPPORT_LIBEDIT=OFF -DPCRE2_SUPPORT_LIBZ=ON -DPCRE2_SYMVERS=OFF
	-DPCRE2_SHOW_REPORT=OFF"
PORT_PROGRAMS="pcre2test:test/pcre2test pcre2grep:data/bin/pcre2grep"
PORT_TEST_DATA="testdata:test/pcre2 ports/pcre2/runtests.sh:test/pcre2/runtests.sh"
PORT_LIBRARIES=""
