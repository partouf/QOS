# zlib (https://zlib.net): deflate compression, gzip files, as
# lib/libz.so (shared only: -lz, find_package(ZLIB), ZLIB::ZLIB).
# --programs: its test programs, test/zexample (zlib's self-test, on the
# test disk, tools/make_test_disk.sh: run it as "data/test/zexample
# etc/foo.gz") and test/minigzip (gzip and gunzip a file:
# "data/test/minigzip etc/motd.txt", "data/test/minigzip -d etc/motd.txt.gz").
# ZLIB_BUILD_TESTING builds those two; the targets leave out infcover,
# which needs gcc's -coverage.
PORT_VERSION=1.3.2
PORT_URL=https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz
PORT_SHA256=bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16
PORT_SOURCE=zlib-1.3.2
PORT_OPTIONS="-DZLIB_BUILD_SHARED=ON -DZLIB_BUILD_STATIC=OFF -DZLIB_BUILD_TESTING=ON"
PORT_TARGETS="zlib zlib_example minigzip"
PORT_PROGRAMS="zlib_example:test/zexample minigzip:test/minigzip"
PORT_LIBRARIES="libz.so"
