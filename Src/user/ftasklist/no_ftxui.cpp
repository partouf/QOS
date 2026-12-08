// ftasklist, built without FTXUI (the port ftxui wasn't there): says so
#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

int main()
{
	qos::runtime::println(qos::runtime::stream::err(), "ftasklist: built without FTXUI (./ports.sh ftxui, then ./build.sh ftasklist)");
	return 2;
}
