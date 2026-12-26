// pthreadtest: POSIX threads (libposix on QKernel's module threads,
// Docs/Threads.md). Each check prints a line; the last one says how many
// failed, and the exit code is 0 if none did.
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

namespace pthreadtest::detail {

constexpr int THREADS = 4;
constexpr int COUNT = 100000;

int checks;
int failed;

void check(const char *what, const bool ok)
{
	++checks;
	failed += ok ? 0 : 1;
	printf("pthreadtest: %s %s\n", what, ok ? "ok" : "FAILED");
	fflush(stdout);
}

// A counter only the mutex protects (no atomics)
pthread_mutex_t counter_mutex = PTHREAD_MUTEX_INITIALIZER;
long counter;

void *count(void *)
{
	for (int i = 0; i < COUNT; ++i) {
		pthread_mutex_lock(&counter_mutex);
		counter = counter + 1;
		pthread_mutex_unlock(&counter_mutex);
	}
	return reinterpret_cast<void *>(static_cast<std::uintptr_t>(7));
}

// A queue: one producer, consumers waiting on a condition
constexpr int ITEMS = 2000;
pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t queue_changed = PTHREAD_COND_INITIALIZER;
int queue[16];
int queued;
bool is_done;
long consumed_sum;

void *consume(void *)
{
	long sum = 0;
	pthread_mutex_lock(&queue_mutex);
	for (;;) {
		while (queued == 0 && !is_done) {
			pthread_cond_wait(&queue_changed, &queue_mutex);
		}
		if (queued == 0) {
			break;
		}
		sum += queue[--queued];
		pthread_cond_broadcast(&queue_changed);
	}
	consumed_sum += sum;
	pthread_mutex_unlock(&queue_mutex);
	return nullptr;
}

void produce()
{
	for (int item = 1; item <= ITEMS; ++item) {
		pthread_mutex_lock(&queue_mutex);
		while (queued == 16) {
			pthread_cond_wait(&queue_changed, &queue_mutex);
		}
		queue[queued++] = item;
		pthread_cond_signal(&queue_changed);
		pthread_mutex_unlock(&queue_mutex);
	}
	pthread_mutex_lock(&queue_mutex);
	is_done = true;
	pthread_cond_broadcast(&queue_changed);
	pthread_mutex_unlock(&queue_mutex);
}

// once, keys, barrier
pthread_once_t once = PTHREAD_ONCE_INIT;
std::atomic<int> once_runs;
pthread_key_t key;
std::atomic<int> destructor_runs;
pthread_barrier_t barrier;
std::atomic<int> barrier_phase_errors;
std::atomic<int> serial_threads;
std::atomic<int> arrived[3];

void run_once()
{
	once_runs.fetch_add(1);
	struct timespec pause{0, 20000000};
	nanosleep(&pause, nullptr);	// the others must wait for it
}

void *once_keys_barrier(void *argument)
{
	pthread_once(&once, run_once);
	const auto mine = reinterpret_cast<std::uintptr_t>(argument);
	pthread_setspecific(key, argument);
	for (int round = 0; round < 3; ++round) {
		arrived[round].fetch_add(1);
		if (pthread_barrier_wait(&barrier) == PTHREAD_BARRIER_SERIAL_THREAD) {
			serial_threads.fetch_add(1);
		}
		if (arrived[round].load() != THREADS) {
			barrier_phase_errors.fetch_add(1);	// passed before everyone arrived
		}
	}
	return reinterpret_cast<std::uintptr_t>(pthread_getspecific(key)) == mine ? nullptr : argument;
}

// errno, malloc and printf from several threads at once
void *errno_malloc_printf(void *argument)
{
	const auto number = reinterpret_cast<std::uintptr_t>(argument);
	errno = 0;
	if (close(-1) != -1 || errno != EBADF) {
		return argument;
	}
	for (int i = 0; i < 2000; ++i) {
		auto *block = static_cast<unsigned char *>(malloc(16 + (i * 37 + number * 101) % 3000));
		if (block == nullptr) {
			return argument;
		}
		block[0] = static_cast<unsigned char>(number);
		free(block);
	}
	printf("pthreadtest: thread %u: this line stays whole\n", static_cast<unsigned>(number));
	return errno == EBADF ? nullptr : argument;
}

// semaphores: two threads take turns
sem_t ping;
sem_t pong;
constexpr int TURNS = 500;

void *answer(void *)
{
	for (int i = 0; i < TURNS; ++i) {
		sem_wait(&ping);
		sem_post(&pong);
	}
	return nullptr;
}

// read-write lock: writers keep two values equal, readers check them
pthread_rwlock_t rwlock = PTHREAD_RWLOCK_INITIALIZER;
long first_value;
long second_value;
std::atomic<int> torn_reads;

void *read_or_write(void *argument)
{
	const bool is_writer = argument != nullptr;
	for (int i = 0; i < 20000; ++i) {
		if (is_writer) {
			pthread_rwlock_wrlock(&rwlock);
			++first_value;
			++second_value;
			pthread_rwlock_unlock(&rwlock);
		} else {
			pthread_rwlock_rdlock(&rwlock);
			torn_reads.fetch_add(first_value != second_value ? 1 : 0);
			pthread_rwlock_unlock(&rwlock);
		}
	}
	return nullptr;
}

std::atomic<int> detached_done;

void *detached(void *)
{
	detached_done.fetch_add(1);
	return nullptr;
}

pthread_t main_thread;

void *joins_main(void *)
{
	return reinterpret_cast<void *>(static_cast<std::uintptr_t>(pthread_join(main_thread, nullptr)));
}

// _exit in a thread ends the program, with its code, whatever the main
// thread does meanwhile: in a copy, which the original waits for
enum class Main { JOINS, SLEEPS, SPINS };
constexpr int CODE = 7;
constexpr int NO_CORE = 99;

void *ends_program(void *)
{
	const struct timespec pause{0, 20000000};
	nanosleep(&pause, nullptr);	// the main thread is where it stays by now
	_exit(CODE);
}

[[noreturn]] void run_ended(const Main what)
{
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	if (what == Main::SPINS) {	// it needs another core than the spinning one
		pthread_attr_setplacement_np(&attributes, PTHREAD_WORK_HEAVY, PTHREAD_SHARED_MEMORY_RARELY, PTHREAD_IF_UNMET_FAIL);
	}
	pthread_t thread;
	if (pthread_create(&thread, &attributes, ends_program, nullptr) != 0) {
		_exit(NO_CORE);
	}
	if (what == Main::JOINS) {
		pthread_join(thread, nullptr);
	} else if (what == Main::SLEEPS) {
		sleep(60);
	}
	for (volatile bool is_on = true; is_on;) {
	}
	_exit(1);
}

void check_exit(const char *text, const Main what)
{
	const pid_t copy = fork();
	if (copy == 0) {
		run_ended(what);
	}
	int status = 0;
	pid_t ended = 0;
	for (int i = 0; i < 300 && copy > 0 && ended == 0; ++i) {
		const struct timespec pause{0, 10000000};
		nanosleep(&pause, nullptr);
		ended = waitpid(copy, &status, WNOHANG);
	}
	if (ended == 0 && copy > 0) {
		kill(copy, SIGKILL);
	}
	if (ended == copy && WIFEXITED(status) && WEXITSTATUS(status) == NO_CORE) {
		printf("pthreadtest: %s: no core free for it, left out\n", text);
		return;
	}
	check(text, copy > 0 && ended == copy && WIFEXITED(status) && WEXITSTATUS(status) == CODE);
}

} // namespace pthreadtest::detail

int main()
{
	namespace t = pthreadtest::detail;
	t::main_thread = pthread_self();
	t::check("pthread_main_np in main", pthread_main_np() == 1);

	// mutex: 4 threads and main count under it
	pthread_t threads[t::THREADS];
	bool started = true;
	for (auto &thread : threads) {
		started = started && pthread_create(&thread, nullptr, t::count, nullptr) == 0;
	}
	t::check("4 threads created", started);
	t::count(nullptr);
	bool results_ok = true;
	for (auto &thread : threads) {
		void *result = nullptr;
		results_ok = results_ok && pthread_join(thread, &result) == 0
			&& result == reinterpret_cast<void *>(static_cast<std::uintptr_t>(7));
	}
	t::check("joined, each returned 7", results_ok);
	printf("pthreadtest: counter %ld (of %d)\n", t::counter, (t::THREADS + 1) * t::COUNT);
	t::check("the mutex kept the counter exact", t::counter == (t::THREADS + 1) * t::COUNT);
	t::check("a joined thread can't be joined again", pthread_join(threads[0], nullptr) == ESRCH);
	t::check("joining itself is EDEADLK", pthread_join(pthread_self(), nullptr) == EDEADLK);

	// condition: a queue
	pthread_t consumers[3];
	for (auto &consumer : consumers) {
		pthread_create(&consumer, nullptr, t::consume, nullptr);
	}
	t::produce();
	for (auto &consumer : consumers) {
		pthread_join(consumer, nullptr);
	}
	t::check("condition: every item consumed once", t::consumed_sum == static_cast<long>(t::ITEMS) * (t::ITEMS + 1) / 2);

	// once, keys with destructors, barrier
	pthread_key_create(&t::key, [](void *) { t::destructor_runs.fetch_add(1); });
	pthread_barrier_init(&t::barrier, nullptr, t::THREADS);
	for (std::uintptr_t i = 0; i < t::THREADS; ++i) {
		pthread_create(&threads[i], nullptr, t::once_keys_barrier, reinterpret_cast<void *>(i + 1));
	}
	bool keys_ok = true;
	for (auto &thread : threads) {
		void *result = &keys_ok;
		pthread_join(thread, &result);
		keys_ok = keys_ok && result == nullptr;
	}
	t::check("pthread_once ran once", t::once_runs.load() == 1);
	t::check("each thread kept its own key value", keys_ok);
	t::check("key destructors ran for each thread", t::destructor_runs.load() == t::THREADS);
	t::check("the barrier held everyone back", t::barrier_phase_errors.load() == 0);
	t::check("one serial thread per round", t::serial_threads.load() == 3);

	// errno per thread, malloc and printf from several at once
	errno = 0;
	for (std::uintptr_t i = 0; i < t::THREADS; ++i) {
		pthread_create(&threads[i], nullptr, t::errno_malloc_printf, reinterpret_cast<void *>(i + 1));
	}
	bool errno_ok = true;
	for (auto &thread : threads) {
		void *result = &errno_ok;
		pthread_join(thread, &result);
		errno_ok = errno_ok && result == nullptr;
	}
	t::check("errno, malloc and printf in threads", errno_ok);
	t::check("main's errno untouched by them", errno == 0);

	// semaphores
	sem_init(&t::ping, 0, 0);
	sem_init(&t::pong, 0, 0);
	pthread_t answering;
	pthread_create(&answering, nullptr, t::answer, nullptr);
	for (int i = 0; i < t::TURNS; ++i) {
		sem_post(&t::ping);
		sem_wait(&t::pong);
	}
	pthread_join(answering, nullptr);
	int value = -1;
	sem_getvalue(&t::ping, &value);
	t::check("semaphores: 500 turns", value == 0);

	// read-write lock
	pthread_create(&threads[0], nullptr, t::read_or_write, &value);
	pthread_create(&threads[1], nullptr, t::read_or_write, nullptr);
	pthread_create(&threads[2], nullptr, t::read_or_write, nullptr);
	pthread_create(&threads[3], nullptr, t::read_or_write, &value);
	for (auto &thread : threads) {
		pthread_join(thread, nullptr);
	}
	t::check("rwlock: no torn reads", t::torn_reads.load() == 0 && t::first_value == 40000);

	// a timed wait that times out
	pthread_mutex_lock(&t::queue_mutex);
	struct timespec deadline;
	clock_gettime(CLOCK_REALTIME, &deadline);
	const auto before = deadline;
	deadline.tv_nsec += 50000000;
	if (deadline.tv_nsec >= 1000000000) {
		deadline.tv_nsec -= 1000000000;
		++deadline.tv_sec;
	}
	const int timed = pthread_cond_timedwait(&t::queue_changed, &t::queue_mutex, &deadline);
	struct timespec after;
	clock_gettime(CLOCK_REALTIME, &after);
	pthread_mutex_unlock(&t::queue_mutex);
	const long waited_ms = (after.tv_sec - before.tv_sec) * 1000 + (after.tv_nsec - before.tv_nsec) / 1000000;
	printf("pthreadtest: timed wait took %ld ms (asked 50)\n", waited_ms);
	t::check("cond_timedwait times out", timed == ETIMEDOUT && waited_ms >= 45 && waited_ms < 1000);

	// recursive and error-checking mutexes
	pthread_mutexattr_t attributes;
	pthread_mutexattr_init(&attributes);
	pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_t recursive;
	pthread_mutex_init(&recursive, &attributes);
	t::check("recursive mutex twice", pthread_mutex_lock(&recursive) == 0 && pthread_mutex_lock(&recursive) == 0
		&& pthread_mutex_unlock(&recursive) == 0 && pthread_mutex_unlock(&recursive) == 0
		&& pthread_mutex_unlock(&recursive) == EPERM);
	pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_ERRORCHECK);
	pthread_mutex_t checking;
	pthread_mutex_init(&checking, &attributes);
	pthread_mutex_lock(&checking);
	t::check("error-checking mutex: EDEADLK", pthread_mutex_lock(&checking) == EDEADLK);
	pthread_mutex_unlock(&checking);

	// detached threads, more than the table holds at once: they must be reaped
	pthread_attr_t detach;
	pthread_attr_init(&detach);
	pthread_attr_setdetachstate(&detach, PTHREAD_CREATE_DETACHED);
	pthread_attr_setplacement_np(&detach, PTHREAD_WORK_LIGHT, PTHREAD_SHARED_MEMORY_RARELY,
		PTHREAD_IF_UNMET_START_ANYWAY);
	int detached_started = 0;
	for (int i = 0; i < 100; ++i) {
		pthread_t thread;
		for (int tries = 0; tries < 1000 && pthread_create(&thread, &detach, t::detached, nullptr) != 0; ++tries) {
			sched_yield();	// the table may be full until the reaper frees some
		}
		++detached_started;
	}
	for (int waits = 0; waits < 2000 && t::detached_done.load() != 100; ++waits) {
		struct timespec pause{0, 1000000};
		nanosleep(&pause, nullptr);
	}
	printf("pthreadtest: %d detached threads ran\n", t::detached_done.load());
	t::check("100 detached threads ran and were reaped", detached_started == 100 && t::detached_done.load() == 100);

	pthread_t joiner;
	pthread_create(&joiner, nullptr, t::joins_main, nullptr);
	void *join_result = nullptr;
	pthread_join(joiner, &join_result);
	t::check("the main thread can't be joined", join_result == reinterpret_cast<void *>(static_cast<std::uintptr_t>(ESRCH)));

	t::check_exit("_exit in a thread, the main thread in pthread_join", t::Main::JOINS);
	t::check_exit("_exit in a thread, the main thread sleeping", t::Main::SLEEPS);
	t::check_exit("_exit in a thread, the main thread spinning", t::Main::SPINS);

	printf("pthreadtest: %d checks, %d failed\n", t::checks, t::failed);
	return t::failed == 0 ? 0 : 1;
}
