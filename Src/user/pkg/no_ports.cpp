// pkg without the ports it needs (./ports.sh zlib openssl curl libstdcxx
// libsolv): it only says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "pkg: built without the ports zlib, openssl, curl, libstdcxx or libsolv");
	return 1;
}
