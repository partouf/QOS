# libarchive (https://libarchive.org, BSD): reading and writing archives,
# and its tar, bsdtar, as data/bin/tar (tar, cpio, zip, ... in one program;
# gzip with -z through the port zlib, xz and lzma with -J through the port
# xz's liblzma, both built in, no program started).
# Build the ports zlib and xz first. The library is static (only bsdtar uses it).
# The other compressors and formats that need libraries of their own
# (bzip2, zstd, lz4, ...), ACLs, extended attributes, iconv and
# OpenSSL's hashes are off. Its configure links its test programs
# (ports/libarchive/checks.cmake).
PORT_VERSION=3.8.11
PORT_URL=https://github.com/libarchive/libarchive/releases/download/v3.8.11/libarchive-3.8.11.tar.xz
PORT_SHA256=a3dc0872b1b39da34dc18ef1b944f0f11ffd37425d70ae04be679279f1cf43d2
PORT_SOURCE=libarchive-3.8.11
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DENABLE_TAR=ON -DENABLE_TAR_SHARED=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF
	-DENABLE_UNZIP=OFF -DENABLE_TEST=OFF -DENABLE_INSTALL=OFF -DENABLE_ZLIB=ON -DENABLE_BZip2=OFF -DENABLE_LZMA=ON
	-DENABLE_ZSTD=OFF -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_LIBB2=OFF -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF
	-DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF -DENABLE_LIBGCC=OFF -DENABLE_CNG=OFF -DENABLE_OPENSSL=OFF
	-DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_XATTR=OFF -DENABLE_ACL=OFF -DENABLE_ICONV=OFF
	-DENABLE_WERROR=OFF -DCMAKE_PROJECT_libarchive_INCLUDE=$ROOT/ports/libarchive/checks.cmake"
PORT_TARGETS="bsdtar"
PORT_PROGRAMS="bsdtar:data/bin/tar"
