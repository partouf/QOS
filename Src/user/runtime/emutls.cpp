// Emulated thread-local storage for code that clang builds for QOS
// (i686-pc-qos: -femulated-tls by default, since QOS sets up no TLS
// segment): each thread_local / __thread variable is a control object
// (__emutls_v.NAME) and every access calls __emutls_get_address with it.
// As libgcc's: a variable gets an index on its first use, and each thread
// keeps an array of its own copies by index, made on its first access,
// under one pthread key, freed when the thread ends (after its
// thread_local objects' destructors). The pthread functions are libpthread's
// (-lpthread), referred to weakly: a program without it has one thread,
// whose array is kept here instead and never freed (its objects'
// destructors run at exit). gcc builds use native TLS and never call these.
#include <pthread.h>

extern "C" {
[[gnu::weak]] int pthread_once(pthread_once_t *once, void (*function)());
[[gnu::weak]] int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
[[gnu::weak]] void *pthread_getspecific(pthread_key_t key);
[[gnu::weak]] int pthread_setspecific(pthread_key_t key, const void *value);
[[gnu::weak]] int pthread_main_np();
}

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace qos::runtime::emutls {

// libgcc's struct __emutls_object, as the compiler lays it out
struct Object {
	std::uintptr_t size;	// of the variable
	std::uintptr_t align;
	std::uintptr_t index;	// 1, 2, ... once used (0: not yet)
	const void *initial;	// its initial value (size bytes), or nullptr: zeros
};

namespace detail {

// A thread_local object's destructor (__cxa_thread_atexit)
struct Destructor {
	void (*function)(void *);
	void *object;
	Destructor *next;	// registered before it
};

// What a thread keeps: its copies by index, and its destructors
struct Thread {
	void **copies;		// copies[index - 1]
	std::uintptr_t count;
	Destructor *destructors;	// the last registered first
};

constinit std::uintptr_t last_index = 0;	// atomically
constinit Thread only_thread = {};	// without libpthread
constinit pthread_once_t key_once = PTHREAD_ONCE_INIT;
pthread_key_t key;

// The thread's end (the key's destructor): its objects' destructors, the
// last registered first, then its copies
void end_thread(void *argument)
{
	auto *thread = static_cast<Thread *>(argument);
	while (thread->destructors != nullptr) {
		auto *destructor = thread->destructors;
		thread->destructors = destructor->next;
		destructor->function(destructor->object);
		std::free(destructor);
	}
	for (std::uintptr_t i = 0; i < thread->count; ++i) {
		std::free(thread->copies[i]);
	}
	std::free(thread->copies);
	std::free(thread);
}

void make_key()
{
	if (pthread_key_create(&key, end_thread) != 0) {
		std::abort();
	}
}

bool has_threads()
{
	return pthread_key_create != nullptr;
}

Thread &this_thread()
{
	if (!has_threads()) {
		return only_thread;
	}
	pthread_once(&key_once, make_key);
	auto *thread = static_cast<Thread *>(pthread_getspecific(key));
	if (thread == nullptr) {
		thread = static_cast<Thread *>(std::calloc(1, sizeof(Thread)));
		if (thread == nullptr || pthread_setspecific(key, thread) != 0) {
			std::abort();
		}
	}
	return *thread;
}

std::uintptr_t index_of(Object &object)
{
	std::atomic_ref<std::uintptr_t> index{object.index};
	auto seen = index.load(std::memory_order_acquire);
	if (seen != 0) {
		return seen;
	}
	const auto mine = std::atomic_ref<std::uintptr_t>{last_index}.fetch_add(1, std::memory_order_relaxed) + 1;
	// another thread may have given it one meanwhile: that one counts (mine stays unused)
	return index.compare_exchange_strong(seen, mine, std::memory_order_acq_rel) ? mine : seen;
}

void *new_copy(const Object &object)
{
	const std::size_t align = object.align < sizeof(void *) ? sizeof(void *) : object.align;
	void *copy = std::aligned_alloc(align, (object.size + align - 1) / align * align);
	if (copy == nullptr) {
		std::abort();
	}
	if (object.initial != nullptr) {
		std::memcpy(copy, object.initial, object.size);
	} else {
		std::memset(copy, 0, object.size);
	}
	return copy;
}

} // namespace detail

} // namespace qos::runtime::emutls

extern "C" void *__emutls_get_address(qos::runtime::emutls::Object *object)
{
	namespace detail = qos::runtime::emutls::detail;
	const auto index = detail::index_of(*object);
	auto &thread = detail::this_thread();
	if (index > thread.count) {
		const auto count = index + 8;
		auto *copies = static_cast<void **>(std::realloc(thread.copies, count * sizeof(void *)));
		if (copies == nullptr) {
			std::abort();
		}
		std::memset(copies + thread.count, 0, (count - thread.count) * sizeof(void *));
		thread.copies = copies;
		thread.count = count;
	}
	auto &copy = thread.copies[index - 1];
	if (copy == nullptr) {
		copy = detail::new_copy(*object);
	}
	return copy;
}

// A thread_local object's destructor, registered at its first use: in the
// main thread it runs at exit, as a static object's does; in another
// thread when that thread ends
extern "C" int __cxa_atexit(void (*destructor)(void *), void *object, void *dso);

extern "C" int __cxa_thread_atexit(void (*destructor)(void *), void *object, void *dso)
{
	namespace detail = qos::runtime::emutls::detail;
	if (!detail::has_threads() || pthread_main_np() != 0) {
		return __cxa_atexit(destructor, object, dso);
	}
	auto *entry = static_cast<detail::Destructor *>(std::malloc(sizeof(detail::Destructor)));
	if (entry == nullptr) {
		return -1;
	}
	auto &thread = detail::this_thread();
	*entry = detail::Destructor{destructor, object, thread.destructors};
	thread.destructors = entry;
	return 0;
}
