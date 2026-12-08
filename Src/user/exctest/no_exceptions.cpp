// exctest, built without the port libstdcxx (no exceptions): says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "exctest: built without exceptions (./ports.sh libstdcxx, then ./build.sh exctest)");
	return 2;
}
