// cctest without the port crosscables (Src/user/cctest/CMakeLists.txt)
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "cctest: built without the port crosscables (./ports.sh crosscables)");
	return 1;
}
