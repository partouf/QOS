// The test package greet's library (tools/pkg_test): lib/libgreet.so
#include "greet.h"

#include <stdio.h>

const char *greeting_for(const char *name)
{
	static char greeting[128];
	snprintf(greeting, sizeof(greeting), "hello, %s, from libgreet.so", name);
	return greeting;
}
