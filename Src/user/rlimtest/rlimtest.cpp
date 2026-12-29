// rlimtest [PROGRAM]: tests the resource limits (<sys/resource.h>:
// getrlimit, setrlimit, prlimit; QKernel's LIMITS): the defaults
// (qos/abi/limits.h), reading the previous limit, the errors (a bad
// resource, current above maximum, raising maximum, a program that doesn't
// run), and the heap limit: malloc beyond RLIMIT_DATA fails. With PROGRAM
// (the number of another running program) also reads that one's limits.
// Prints every check that fails and a summary; exits with the number of
// failures.
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <pthread.h>
#include <sys/resource.h>

#include "qos/abi/limits.h"
#include "qos/modules/programs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"

#include <cstdint>
#include <string_view>

namespace rlimtest::detail {

constexpr rlim_t MEGABYTE = 1024 * 1024;

std::uint32_t checks;
std::uint32_t failures;

void check(const std::string_view what, const bool ok)
{
	++checks;
	if (!ok) {
		++failures;
		qos::runtime::println(qos::runtime::stream::err(), "rlimtest FAIL: {}", what);
	}
}

bool has_limit(const int resource, const qos::limits::Limit expected)
{
	struct rlimit limit{};
	return getrlimit(resource, &limit) == 0 && limit.rlim_cur == expected.current && limit.rlim_max == expected.maximum;
}

void test_defaults()
{
	const auto &defaults = qos::limits::DEFAULTS;
	check("RLIMIT_CPU", has_limit(RLIMIT_CPU, defaults.cpu));
	check("RLIMIT_FSIZE", has_limit(RLIMIT_FSIZE, defaults.file_size));
	check("RLIMIT_DATA", has_limit(RLIMIT_DATA, defaults.data));
	check("RLIMIT_STACK", has_limit(RLIMIT_STACK, defaults.stack));
	check("RLIMIT_CORE", has_limit(RLIMIT_CORE, defaults.core));
	check("RLIMIT_NOFILE", has_limit(RLIMIT_NOFILE, defaults.open_files));
	check("RLIMIT_AS", has_limit(RLIMIT_AS, defaults.address_space));
	check("RLIMIT_NPROC", has_limit(RLIMIT_NPROC, defaults.programs));
	check("RLIMIT_NTHR", has_limit(RLIMIT_NTHR, defaults.threads));
	check("RLIM_INFINITY for no limit", defaults.cpu.current == RLIM_INFINITY);
}

void test_errors()
{
	struct rlimit limit{};
	errno = 0;
	check("a bad resource", getrlimit(99, &limit) == -1 && errno == EINVAL);
	const struct rlimit inverted{10, 5};
	errno = 0;
	check("current above maximum", setrlimit(RLIMIT_CORE, &inverted) == -1 && errno == EINVAL);
	const struct rlimit raised{1, 2 * qos::limits::DEFAULTS.stack.maximum};
	errno = 0;
	check("raising maximum", setrlimit(RLIMIT_STACK, &raised) == -1 && errno == EPERM);
	errno = 0;
	check("a program that doesn't run", prlimit(999999, RLIMIT_CPU, nullptr, &limit) == -1 && errno == ESRCH);
	errno = 0;
	check("getrlimit(NULL)", getrlimit(RLIMIT_CPU, nullptr) == -1 && errno == EFAULT);
}

void test_setting()
{
	struct rlimit old{};
	const struct rlimit lower{100, 200};
	check("prlimit sets, gives the old one", prlimit(0, RLIMIT_CPU, &lower, &old) == 0 && old.rlim_cur == RLIM_INFINITY
		&& old.rlim_max == RLIM_INFINITY);
	check("the new one", has_limit(RLIMIT_CPU, {100, 200}));
	const struct rlimit up_to_maximum{200, 200};
	check("current up to maximum", setrlimit(RLIMIT_CPU, &up_to_maximum) == 0);
	const struct rlimit above{200, 300};
	errno = 0;
	check("lowered maximum stays", setrlimit(RLIMIT_CPU, &above) == -1 && errno == EPERM);
}

void test_heap()
{
	const struct rlimit data{4 * MEGABYTE, qos::limits::DEFAULTS.data.maximum};
	check("RLIMIT_DATA to 4MB", setrlimit(RLIMIT_DATA, &data) == 0);
	void *small = std::malloc(MEGABYTE);
	check("malloc within it", small != nullptr);
	check("malloc beyond it fails", std::malloc(8 * MEGABYTE) == nullptr);
	const struct rlimit more{32 * MEGABYTE, qos::limits::DEFAULTS.data.maximum};
	check("RLIMIT_DATA up again", setrlimit(RLIMIT_DATA, &more) == 0);
	void *big = std::malloc(8 * MEGABYTE);
	check("then it fits", big != nullptr);
	std::free(big);
	std::free(small);
}

void *wait_for_release(void *argument)
{
	auto *release = static_cast<pthread_mutex_t *>(argument);
	pthread_mutex_lock(release);
	pthread_mutex_unlock(release);
	return nullptr;
}

// RLIMIT_NTHR 3: the first thread and two more run, a third is refused
// (EAGAIN); once one ended there is room again
void test_threads()
{
	constexpr rlim_t THREADS = 3;
	const struct rlimit three{THREADS, RLIM_INFINITY};
	check("RLIMIT_NTHR to 3", setrlimit(RLIMIT_NTHR, &three) == 0);
	pthread_mutex_t release = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_lock(&release);
	pthread_t first;
	pthread_t second;
	pthread_t third;
	const bool two_started = pthread_create(&first, nullptr, wait_for_release, &release) == 0
		&& pthread_create(&second, nullptr, wait_for_release, &release) == 0;
	check("two threads beside the first", two_started);
	check("a third refused: EAGAIN", pthread_create(&third, nullptr, wait_for_release, &release) == EAGAIN);
	pthread_mutex_unlock(&release);
	if (two_started) {
		pthread_join(first, nullptr);
		pthread_join(second, nullptr);
	}
	check("room again once they ended", pthread_create(&third, nullptr, wait_for_release, &release) == 0
		&& pthread_join(third, nullptr) == 0);
	const struct rlimit unlimited{RLIM_INFINITY, RLIM_INFINITY};
	check("RLIMIT_NTHR back", setrlimit(RLIMIT_NTHR, &unlimited) == 0);
}

void test_other(const std::string_view number_text)
{
	pid_t number = 0;
	const auto [end, error] = std::from_chars(number_text.data(), number_text.data() + number_text.size(), number);
	struct rlimit limit{};
	check("another program's limit", error == std::errc{} && prlimit(number, RLIMIT_STACK, nullptr, &limit) == 0
		&& limit.rlim_cur == qos::limits::DEFAULTS.stack.current);
	// changing it: only a daemon (clearances 0-2) may, for a program of its clearance
	// or a less privileged one (it didn't start it; LIMITS follows END's rule)
	struct rlimit cpu{};
	const bool is_read = prlimit(number, RLIMIT_CPU, nullptr, &cpu) == 0;
	struct rlimit lower = cpu;
	lower.rlim_cur = 1000;
	const bool is_set = prlimit(number, RLIMIT_CPU, &lower, nullptr) == 0;
	const int set_error = errno;
	qos::runtime::println("rlimtest: program {}'s CPU limit: read {}, set {} (errno {}), has clearance {}", number, is_read,
		is_set, is_set ? 0 : set_error, qos::runtime::clearance());
	if (qos::runtime::clearance() <= programs::CLEARANCE_DAEMONS) {
		check("a daemon changes another program's limit", is_read && is_set);
	} else {
		check("another program's limit isn't ours to change (EPERM)", is_read && !is_set && set_error == EPERM);
	}
}

} // namespace rlimtest::detail

int main()
{
	rlimtest::detail::test_defaults();
	rlimtest::detail::test_errors();
	rlimtest::detail::test_setting();
	rlimtest::detail::test_heap();
	rlimtest::detail::test_threads();
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() == 1) {
		rlimtest::detail::test_other(arguments[0]);
	}
	qos::runtime::println("rlimtest: {} checks, {} failed", rlimtest::detail::checks, rlimtest::detail::failures);
	return static_cast<int>(rlimtest::detail::failures);
}
