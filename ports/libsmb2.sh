# libsmb2 (https://github.com/sahlberg/libsmb2): SMB2 and SMB3, the
# protocol of Windows' and Samba's shares, as a static library,
# usr/lib/libsmb2.a (find_library(smb2), #include <smb2/libsmb2.h>), for
# bin/smb (Src/user/smb). Its own NTLM, signing and encryption: no Kerberos,
# no OpenSSL. LGPL 2.1.
# ports/libsmb2/qos.cmake: what its CMake has to be told.
PORT_VERSION=7.0.0
PORT_URL=https://github.com/sahlberg/libsmb2/archive/refs/tags/libsmb2-7.0.0.tar.gz
PORT_SHA256=494c238c7b067781d5ceaa89bb588add88d3e6ad3733fb1f65d296ac23fc5590
PORT_SOURCE=libsmb2-libsmb2-7.0.0
PORT_OPTIONS="-DBUILD_SHARED_LIBS=OFF -DENABLE_LIBKRB5=OFF -DENABLE_GSSAPI=OFF -DENABLE_EXAMPLES=OFF -DENABLE_UTILS=OFF
	-DCMAKE_PROJECT_libsmb2_INCLUDE=$ROOT/ports/libsmb2/qos.cmake"
PORT_TARGETS="smb2"
PORT_LIBRARIES=""
