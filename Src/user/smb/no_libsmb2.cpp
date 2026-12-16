// smb without libsmb2 (CMakeLists.txt)
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "smb: built without libsmb2 (./ports.sh libsmb2, then ./build.sh smb)");
	return 1;
}
