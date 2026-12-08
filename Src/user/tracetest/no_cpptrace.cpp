// tracetest, built without the port cpptrace: says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "tracetest: built without cpptrace (./ports.sh libstdcxx libbacktrace cpptrace, then ./build.sh tracetest)");
	return 2;
}
