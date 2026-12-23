// LLVM on QOS (ports/llvm): the parts of libstdc++ that live in the
// library, not in its headers, and that QOS's libstdc++.a (the port
// libstdcxx, built without threads, for programs whose runtime has its own
// operator new) doesn't have. LLVM is compiled with libstdc++'s threads
// (include/bits/c++config.h here) and needs:
//   - std::condition_variable's members, and what std::call_once uses
//     without thread-local storage (<mutex>: a callable in a global
//     std::function, guarded by a global mutex, run by __once_proxy through
//     pthread_once);
//   - std::thread (lld's other flavours and clang's driver name it; LLVM
//     itself starts none, built without threads), on libpthread;
//   - std::future's result base;
//   - __basic_file's constructor, whose argument is the lock type, which
//     threads change (the lock isn't used);
//   - operator new and delete with an alignment, and std::set_new_handler.
// Linked into clang and lld by ports/llvm/build.sh.

#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <future>
#include <mutex>
#include <new>
#include <pthread.h>
#include <thread>

namespace std {

condition_variable::condition_variable() noexcept = default;

condition_variable::~condition_variable() noexcept = default;

void condition_variable::wait(unique_lock<mutex> &lock)
{
	_M_cond.wait(*lock.mutex());
}

void condition_variable::notify_one() noexcept
{
	_M_cond.notify_one();
}

void condition_variable::notify_all() noexcept
{
	_M_cond.notify_all();
}

function<void()> __once_functor;

namespace qos_support {
// The lock call_once holds while __once_functor is set, if any: released
// by __once_proxy before it runs the callable (which may use call_once
// again, with another flag)
unique_lock<mutex> *held_once_lock = nullptr;

new_handler current_new_handler = nullptr;

}

mutex &__get_once_mutex()
{
	static mutex once_mutex;
	return once_mutex;
}

void __set_once_functor_lock_ptr(unique_lock<mutex> *lock)
{
	qos_support::held_once_lock = lock;
}

thread::_State::~_State() = default;

void thread::_M_start_thread(_State_ptr state, void (*)())
{
	// the thread's start: runs the state, then deletes it
	void *(*const run)(void *) = [](void *const started) -> void * {
		const _State_ptr owned{static_cast<_State *>(started)};
		owned->_M_run();
		return nullptr;
	};
	const int error = pthread_create(&_M_id._M_thread, nullptr, run, state.get());
	if (error != 0)
		__throw_system_error(error);
	state.release();	// the thread's now
}

void thread::join()
{
	const int error = pthread_join(_M_id._M_thread, nullptr);
	if (error != 0)
		__throw_system_error(error);
	_M_id = id();
}

void thread::detach()
{
	const int error = pthread_detach(_M_id._M_thread);
	if (error != 0)
		__throw_system_error(error);
	_M_id = id();
}

__future_base::_Result_base::_Result_base() = default;

__future_base::_Result_base::~_Result_base() = default;

__basic_file<char>::__basic_file(__c_lock *) noexcept : _M_cfile(nullptr), _M_cfile_created(false)
{
}

new_handler set_new_handler(const new_handler handler) noexcept
{
	const new_handler previous = qos_support::current_new_handler;
	qos_support::current_new_handler = handler;
	return previous;
}

new_handler get_new_handler() noexcept
{
	return qos_support::current_new_handler;
}

}

extern "C" void __once_proxy()
{
	std::function<void()> callable = std::move(std::__once_functor);
	if (std::unique_lock<std::mutex> *const lock = std::qos_support::held_once_lock) {
		std::qos_support::held_once_lock = nullptr;
		lock->unlock();
	}
	callable();
}

namespace qos_support {

// size bytes aligned to alignment, or null
void *allocate_aligned(const std::size_t size, const std::align_val_t alignment) noexcept
{
	std::size_t bytes = static_cast<std::size_t>(alignment);
	if (bytes < sizeof(void *))
		bytes = sizeof(void *);
	void *memory = nullptr;
	if (posix_memalign(&memory, bytes, size == 0 ? 1 : size) != 0)
		return nullptr;
	return memory;
}

// As the runtime's operator new: no memory ends the program (no exceptions)
void *allocate_aligned_or_end(const std::size_t size, const std::align_val_t alignment)
{
	void *const memory = allocate_aligned(size, alignment);
	if (memory == nullptr)
		std::abort();
	return memory;
}

}

void *operator new(const std::size_t size, const std::align_val_t alignment)
{
	return qos_support::allocate_aligned_or_end(size, alignment);
}

void *operator new[](const std::size_t size, const std::align_val_t alignment)
{
	return qos_support::allocate_aligned_or_end(size, alignment);
}

void *operator new(const std::size_t size, const std::align_val_t alignment, const std::nothrow_t &) noexcept
{
	return qos_support::allocate_aligned(size, alignment);
}

void *operator new[](const std::size_t size, const std::align_val_t alignment, const std::nothrow_t &) noexcept
{
	return qos_support::allocate_aligned(size, alignment);
}

void operator delete(void *const memory, std::align_val_t) noexcept
{
	std::free(memory);
}

void operator delete[](void *const memory, std::align_val_t) noexcept
{
	std::free(memory);
}

void operator delete(void *const memory, std::size_t, std::align_val_t) noexcept
{
	std::free(memory);
}

void operator delete[](void *const memory, std::size_t, std::align_val_t) noexcept
{
	std::free(memory);
}
