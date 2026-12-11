// What picolibc needs from the system to be thread-safe (built with
// -Dsingle-thread=false, -Dstdio-locking=true and
// -Derrno-function=__qos_errno, tools/build_lib.sh): its locks (malloc,
// atexit, the environment, each FILE: <sys/lock.h>'s __retarget_lock_*
// and the static __lock___libc_recursive_mutex) and errno per thread.
// Defining all of them here keeps picolibc's dummies (misc/lock.c) out of
// the link.
#include "thread_records.h"
#include "waiting.h"

#include <stdlib.h>
#include <sys/lock.h>

#include <atomic>
#include <cstdint>

// picolibc declares it only (struct __lock *: _LOCK_T); a lock on a word
// (waiting.h), with an owner and a count for the recursive ones
struct __lock {
	std::uint32_t state;
	qos::posix::thread_records::Record *owner;
	std::uint32_t count;
	std::uint32_t is_taken;	// from the pool below (atomic)
};

namespace qos::posix::libc_locks::detail {

// FILEs and the like make theirs at run time: from here first (the
// first FILEs are opened before malloc may be used safely), then malloc
constexpr std::uint32_t POOL = 32;
constinit __lock pool[POOL] = {};

__lock *make()
{
	for (auto &lock : pool) {
		auto expected = 0u;
		if (std::atomic_ref<std::uint32_t>{lock.is_taken}.compare_exchange_strong(expected, 1u,
			    std::memory_order_acquire)) {
			lock.state = 0;
			lock.owner = nullptr;
			lock.count = 0;
			return &lock;
		}
	}
	return static_cast<__lock *>(calloc(1, sizeof(__lock)));
}

void close(__lock *lock)
{
	if (lock == nullptr) {
		return;
	}
	if (lock >= pool && lock < pool + POOL) {
		std::atomic_ref<std::uint32_t>{lock->is_taken}.store(0, std::memory_order_release);
		return;
	}
	free(lock);
}

void acquire_recursive(__lock *lock)
{
	auto *self = &thread_records::current();
	if (std::atomic_ref<thread_records::Record *>{lock->owner}.load(std::memory_order_relaxed) == self) {
		++lock->count;
		return;
	}
	waiting::lock(lock->state);
	std::atomic_ref<thread_records::Record *>{lock->owner}.store(self, std::memory_order_relaxed);
	lock->count = 1;
}

void release_recursive(__lock *lock)
{
	if (--lock->count != 0) {
		return;
	}
	std::atomic_ref<thread_records::Record *>{lock->owner}.store(nullptr, std::memory_order_relaxed);
	waiting::unlock(lock->state);
}

// The main thread's errno: the global errno, which ports built before
// errno became per thread (their .a files in the sysroot) still use
int main_thread_errno asm("errno") = 0;

} // namespace qos::posix::libc_locks::detail

// malloc's, atexit's, the environment's, ...: one recursive lock for the
// C library's shared state (<sys/lock.h> declares it without C linkage; a
// global variable's name isn't mangled either way)
struct __lock __lock___libc_recursive_mutex = {};

extern "C" {

// errno of the calling thread (picolibc's errno is *__qos_errno())
int *__qos_errno()
{
	auto &self = qos::posix::thread_records::current();
	return &self == &qos::posix::thread_records::main_thread() ? &qos::posix::libc_locks::detail::main_thread_errno
		: &self.error;
}

void __retarget_lock_init(_LOCK_T *lock)
{
	*lock = qos::posix::libc_locks::detail::make();
}

void __retarget_lock_init_recursive(_LOCK_T *lock)
{
	*lock = qos::posix::libc_locks::detail::make();
}

void __retarget_lock_close(_LOCK_T lock)
{
	qos::posix::libc_locks::detail::close(lock);
}

void __retarget_lock_close_recursive(_LOCK_T lock)
{
	qos::posix::libc_locks::detail::close(lock);
}

void __retarget_lock_acquire(_LOCK_T lock)
{
	if (lock != nullptr) {
		qos::posix::waiting::lock(lock->state);
	}
}

void __retarget_lock_acquire_recursive(_LOCK_T lock)
{
	if (lock != nullptr) {
		qos::posix::libc_locks::detail::acquire_recursive(lock);
	}
}

void __retarget_lock_release(_LOCK_T lock)
{
	if (lock != nullptr) {
		qos::posix::waiting::unlock(lock->state);
	}
}

void __retarget_lock_release_recursive(_LOCK_T lock)
{
	if (lock != nullptr) {
		qos::posix::libc_locks::detail::release_recursive(lock);
	}
}

} // extern "C"
