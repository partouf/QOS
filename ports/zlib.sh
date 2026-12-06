# zlib (https://zlib.net): deflate compression, gzip files. Static only.
# --programs: its test programs, bin/zexample (zlib's self-test: run it
# as "zexample etc/foo.gz") and bin/minigzip (gzip and gunzip a file:
# "minigzip etc/motd.txt", "minigzip -d etc/motd.txt.gz").
# ZLIB_BUILD_TESTING builds those two; the targets leave out infcover,
# which needs gcc's -coverage.
PORT_VERSION=1.3.2
PORT_URL=https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz
PORT_SHA256=bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16
PORT_SOURCE=zlib-1.3.2
PORT_OPTIONS="-DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_TESTING=ON"
PORT_TARGETS="zlibstatic zlib_static_example static_minigzip"
PORT_PROGRAMS="zlib_static_example:zexample static_minigzip:minigzip"
