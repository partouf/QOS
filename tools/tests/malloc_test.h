/* The names third_party/picolibc/libc/stdlib/qos-malloc.c gets in the host
 * test (tools/tests/malloc_test.cpp), beside the build machine's own malloc */
#ifndef QOS_MALLOC_TEST_H
#define QOS_MALLOC_TEST_H

#include <stddef.h>

#ifdef QOS_MALLOC_HOST_TEST /* qos-malloc.c only: its definitions renamed */
#define malloc             test_malloc
#define free               test_free
#define calloc             test_calloc
#define realloc            test_realloc
#define memalign           test_memalign
#define aligned_alloc      test_aligned_alloc
#define posix_memalign     test_posix_memalign
#define valloc             test_valloc
#define pvalloc            test_pvalloc
#define malloc_usable_size test_malloc_usable_size
#define mallinfo           test_mallinfo
#define malloc_stats       test_malloc_stats
#define mallopt            test_mallopt
#define sbrk               test_sbrk

#define MALLOC_LOCK()
#define MALLOC_UNLOCK()
#endif

struct test_mallinfo {
    size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};

#ifdef __cplusplus
extern "C" {
#endif
void *test_sbrk(ptrdiff_t increment);
void *test_malloc(size_t n);
void  test_free(void *p);
void *test_calloc(size_t count, size_t each);
void *test_realloc(void *p, size_t n);
void *test_memalign(size_t align, size_t n);
int   test_posix_memalign(void **result, size_t align, size_t n);
size_t test_malloc_usable_size(void *p);
struct test_mallinfo test_mallinfo(void);
long  malloc_test_check(void *const *firsts, size_t regions);
#ifdef __cplusplus
}
#endif

#endif
