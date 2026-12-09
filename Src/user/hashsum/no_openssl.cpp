// hashsum, built without the port openssl: says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "hashsum: built without OpenSSL (./ports.sh openssl, then ./build.sh hashsum)");
	return 2;
}
