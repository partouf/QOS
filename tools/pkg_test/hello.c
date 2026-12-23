// The test package hello's program (tools/pkg_test): bin/hello, which needs
// libgreet.so from the package greet. Prints a greeting for its first
// argument (or "QOS") and exits with 0.
#include "greet.h"

#include <stdio.h>

int main(int argc, char *argv[])
{
	printf("%s\n", greeting_for(argc > 1 ? argv[1] : "QOS"));
	return 0;
}
