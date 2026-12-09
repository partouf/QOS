// Emulated thread-local storage for code that clang builds for QOS
// (i686-pc-qos: -femulated-tls by default, since QOS sets up no TLS
// segment): each thread_local / __thread variable is a control object
// (__emutls_v.NAME) and every access calls __emutls_get_address with it.
// libgcc's own (in libgcc_eh.a) needs pthread_key_create and friends,
// which QOS doesn't have; programs are single-threaded, so the variable's
// storage is made once, on its first use, and kept until the program
// ends; a thread_local object's destructor runs at exit. gcc builds use
// native TLS and never call these.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace qos::runtime::emutls {

// libgcc's struct __emutls_object, as the compiler lays it out
struct Object {
	std::uintptr_t size;	// of the variable
	std::uintptr_t align;
	void *storage;		// libgcc keeps an index here; QOS the storage itself
	const void *initial;	// its initial value (size bytes), or nullptr: zeros
};

} // namespace qos::runtime::emutls

extern "C" void *__emutls_get_address(qos::runtime::emutls::Object *object)
{
	if (object->storage == nullptr) {
		const std::size_t align = object->align < sizeof(void *) ? sizeof(void *) : object->align;
		void *storage = std::aligned_alloc(align, (object->size + align - 1) / align * align);
		if (storage == nullptr) {
			std::abort();
		}
		if (object->initial != nullptr) {
			std::memcpy(storage, object->initial, object->size);
		} else {
			std::memset(storage, 0, object->size);
		}
		object->storage = storage;
	}
	return object->storage;
}

// A thread_local object's destructor, registered at its first use: with
// one thread it runs at exit, as a static object's does
extern "C" int __cxa_atexit(void (*destructor)(void *), void *object, void *dso);

extern "C" int __cxa_thread_atexit(void (*destructor)(void *), void *object, void *dso)
{
	return __cxa_atexit(destructor, object, dso);
}
