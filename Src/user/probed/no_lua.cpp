// probed, built without Lua (the port lua wasn't there): says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "probed: built without Lua (./ports.sh lua, then ./build.sh probed)");
	return 2;
}
