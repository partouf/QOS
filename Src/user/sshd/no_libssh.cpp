// sshd without libssh (the port isn't built: ./ports.sh openssl zlib libssh)
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "sshd: built without libssh (./ports.sh libssh)");
	return 1;
}
