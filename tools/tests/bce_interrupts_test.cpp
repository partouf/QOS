// Host test of how the module bce notices that its interrupts don't arrive
// (Src/modules/bce/interrupt_watch.h; tools/tests/run.sh)
#include "interrupt_watch.h"

#include <cstdio>

namespace {

int checks = 0;
int failed = 0;

void check(const bool ok, const char *what)
{
	++checks;
	if (!ok) {
		++failed;
		std::printf("FAILED: %s\n", what);
	}
}

using bce::interrupt_watch::MISSES_ALLOWED;
using bce::interrupt_watch::Verdict;
using bce::interrupt_watch::Watch;

} // namespace

int main()
{
	{
		Watch watch;
		bool is_fine = true;
		for (std::uint32_t i = 1; i < 100; ++i) {
			is_fine = is_fine && watch.look(i, i % 2 == 0) == Verdict::FINE;
		}
		check(is_fine, "interrupts that come are fine");
	}
	{
		Watch watch;
		bool is_fine = true;
		for (int i = 0; i < 100; ++i) {
			is_fine = is_fine && watch.look(0, false) == Verdict::FINE;
		}
		check(is_fine, "a chip without news owes no interrupt");
	}
	{
		Watch watch;
		bool is_missed = true;
		for (std::uint32_t i = 1; i < MISSES_ALLOWED; ++i) {
			is_missed = is_missed && watch.look(0, true) == Verdict::MISSED;
		}
		check(is_missed, "the first misses arm it again");
		check(watch.look(0, true) == Verdict::GIVE_UP, "then it gives up");
	}
	{
		Watch watch;
		bool never_gives_up = true;
		for (std::uint32_t i = 1; i < 100; ++i) {
			never_gives_up = never_gives_up && watch.look(i / MISSES_ALLOWED, true) != Verdict::GIVE_UP;
		}
		check(never_gives_up, "one that comes now and then starts the count over");
	}
	{
		Watch watch;
		check(watch.look(0xFFFFFFFF, true) == Verdict::FINE && watch.look(0, true) == Verdict::FINE, "the count may wrap");
	}
	std::printf("bce_interrupts: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
