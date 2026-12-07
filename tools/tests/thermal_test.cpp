// Host test of the module thermal's AMD part (Src/modules/thermal/
// amd_temperature.h; tools/tests/run.sh): families and models from CPUID,
// which ones report D18F3xA4, and the register as a temperature (as Linux's
// k10temp computes it).
#include "amd_temperature.h"

#include <cstdio>
#include <string>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const std::string &what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what.c_str());
	}
}

namespace amd = qos::thermal::amd;

void test_cpuid()
{
	// E-350 (Zacate): family 0Fh + extended 05h = 14h, model 1
	check(amd::family_of(0x00500F10) == 0x14 && amd::model_of(0x00500F10) == 0x01, "E-350: family 14h model 1");
	check(amd::is_supported(0x14, 0x01), "family 14h reads D18F3xA4");
	// Phenom II X4: family 10h model 4
	check(amd::family_of(0x00100F42) == 0x10 && amd::model_of(0x00100F42) == 0x04, "Phenom II: family 10h model 4");
	// Carrizo: family 15h model 60h, read elsewhere
	check(amd::family_of(0x00660F01) == 0x15 && amd::model_of(0x00660F01) == 0x60, "Carrizo: family 15h model 60h");
	check(!amd::is_supported(0x15, 0x60) && !amd::is_supported(0x15, 0x70) && amd::is_supported(0x15, 0x02),
		"family 15h: models before 60h only");
	// Ryzen (17h) and an Intel family 6: no
	check(!amd::is_supported(0x17, 0x01) && !amd::is_supported(0x06, 0x9E), "family 17h and Intel family 6: not supported");
}

void test_temperature()
{
	check(amd::millicelsius_from(480u << 21) == 60000, "CurTmp 480: 60 C");
	check(amd::millicelsius_from((493u << 21) | 0x1FFFFF) == 61625, "the bits below CurTmp don't count");
	check(amd::millicelsius_from(0) == 0, "0 C");
	check(amd::millicelsius_from(0x7FFu << 21) == 255875, "the largest: 255.875 C");
}

} // namespace

int main()
{
	test_cpuid();
	test_temperature();
	std::printf("thermal: %d checks, %d failed\n", checks, failed);
	return failed;
}
