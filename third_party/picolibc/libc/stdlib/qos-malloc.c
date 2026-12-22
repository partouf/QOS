/*
 * QOS's malloc, in place of picolibc's (which walks one list of free
 * blocks in malloc and another in free: slow with a large heap). TLSF, a
 * two-level segregated fit: free blocks are kept in lists by size, a first
 * level per power of two and SL_COUNT steps within it, with a bitmap per
 * level saying which lists hold a block; so malloc, free and realloc take
 * the same few steps whatever the heap holds.
 *
 * A block is a header (its size with two flags, and the size of the block
 * before it, valid while that one is free) and what the program gets; a
 * free block keeps its list links where the program's bytes were. Free
 * neighbours are always merged. The heap grows with sbrk, at its end a
 * header of size 0 that is never free (the sentinel); memory sbrk gives
 * right after it joins the last block, memory elsewhere (sbrk used by
 * someone else meanwhile) starts a region of its own. Nothing is given
 * back to the system. One lock, the C library's.
 *
 * QOS_MALLOC_HOST_TEST: built for tools/tests/malloc_test.cpp (no lock,
 * the names given by the test).
 */
#define _DEFAULT_SOURCE
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef QOS_MALLOC_HOST_TEST
#include "malloc_test.h"
#else
#include <malloc.h>
#include <sys/lock.h>
#define MALLOC_LOCK()   __LIBC_LOCK()
#define MALLOC_UNLOCK() __LIBC_UNLOCK()
#endif

#define ALIGN_LOG2  4
#define ALIGN       ((size_t)1 << ALIGN_LOG2)       /* of every block and pointer */
#define HEADER      ALIGN                           /* a block's header, rounded to ALIGN */
#define SL_LOG2     5
#define SL_COUNT    (1u << SL_LOG2)                 /* steps within a power of two */
#define FL_SHIFT    (SL_LOG2 + ALIGN_LOG2)
#define SMALL_BLOCK ((size_t)1 << FL_SHIFT)         /* below it: one list per ALIGN */
#define FL_MAX_LOG2 (sizeof(size_t) == 8 ? 47 : 31) /* the largest block: below 2^FL_MAX_LOG2 */
#define FL_COUNT    (FL_MAX_LOG2 - FL_SHIFT + 1)
#define LARGEST     (((size_t)1 << FL_MAX_LOG2) - ALIGN)
#define PAGE        ((size_t)4096)
#define GROW_LEAST  ((size_t)256 * 1024)            /* sbrk at least this much at once */

#define IS_FREE   ((size_t)1)
#define PREV_FREE ((size_t)2)
#define FLAGS     (IS_FREE | PREV_FREE)

typedef struct block {
    size_t size;       /* the whole block, header included; the flags below ALIGN */
    size_t prev_size;  /* the block before, while it is free */
} block_t;

typedef struct links {
    block_t *next;
    block_t *prev;
} links_t;

#define MIN_BLOCK ((HEADER + sizeof(links_t) + ALIGN - 1) & ~(ALIGN - 1))

_Static_assert(sizeof(block_t) <= HEADER, "a header fits in HEADER");

static block_t *lists[FL_COUNT][SL_COUNT];
static uint32_t second_maps[FL_COUNT];
static uint64_t first_map;
static block_t *sentinel; /* the heap's end, nothing before the first sbrk */
static size_t   arena;    /* bytes from sbrk */
static size_t   free_bytes;
static size_t   free_blocks;

static inline size_t
size_of(const block_t *b)
{
    return b->size & ~FLAGS;
}

static inline bool
is_free(const block_t *b)
{
    return (b->size & IS_FREE) != 0;
}

static inline block_t *
after(block_t *b)
{
    return (block_t *)((char *)b + size_of(b));
}

static inline links_t *
links_of(block_t *b)
{
    return (links_t *)((char *)b + HEADER);
}

static inline void *
payload_of(block_t *b)
{
    return (char *)b + HEADER;
}

static inline block_t *
block_of(void *p)
{
    return (block_t *)((char *)p - HEADER);
}

static inline unsigned
highest_bit(size_t x)
{
    return (unsigned)(sizeof(unsigned long long) * 8 - 1) - (unsigned)__builtin_clzll((unsigned long long)x);
}

/* The list a free block of size belongs to */
static void
list_of(size_t size, unsigned *first, unsigned *second)
{
    if (size < SMALL_BLOCK) {
        *first = 0;
        *second = (unsigned)(size >> ALIGN_LOG2);
        return;
    }
    unsigned high = highest_bit(size);
    *second = (unsigned)(size >> (high - SL_LOG2)) - SL_COUNT;
    *first = high - FL_SHIFT + 1;
}

/* The first list whose every block holds size: size rounded up to the
 * next step of its power of two */
static void
list_holding(size_t size, unsigned *first, unsigned *second)
{
    if (size >= SMALL_BLOCK)
        size += ((size_t)1 << (highest_bit(size) - SL_LOG2)) - 1;
    list_of(size, first, second);
}

static void
insert(block_t *b)
{
    unsigned first, second;
    list_of(size_of(b), &first, &second);
    links_t *l = links_of(b);
    l->prev = NULL;
    l->next = lists[first][second];
    if (l->next != NULL)
        links_of(l->next)->prev = b;
    lists[first][second] = b;
    second_maps[first] |= 1u << second;
    first_map |= (uint64_t)1 << first;
    free_bytes += size_of(b);
    free_blocks++;
}

static void
take_out(block_t *b)
{
    unsigned first, second;
    list_of(size_of(b), &first, &second);
    links_t *l = links_of(b);
    if (l->next != NULL)
        links_of(l->next)->prev = l->prev;
    if (l->prev != NULL)
        links_of(l->prev)->next = l->next;
    else {
        lists[first][second] = l->next;
        if (l->next == NULL) {
            second_maps[first] &= ~(1u << second);
            if (second_maps[first] == 0)
                first_map &= ~((uint64_t)1 << first);
        }
    }
    free_bytes -= size_of(b);
    free_blocks--;
}

/* A free block that holds size, still in its list; NULL if there is none */
static block_t *
find(size_t size)
{
    unsigned first, second;
    list_holding(size, &first, &second);
    if (first >= FL_COUNT)
        return NULL;
    uint32_t seconds = second_maps[first] & (~0u << second);
    if (seconds == 0) {
        uint64_t firsts = first + 1 < 64 ? first_map & (~(uint64_t)0 << (first + 1)) : 0;
        if (firsts == 0)
            return NULL;
        first = (unsigned)__builtin_ctzll(firsts);
        seconds = second_maps[first];
    }
    return lists[first][__builtin_ctz(seconds)];
}

/* b, not in a list, becomes free: merged with free neighbours and put in
 * its list; the block after it learns that */
static void
release(block_t *b)
{
    if (b->size & PREV_FREE) {
        block_t *before = (block_t *)((char *)b - b->prev_size);
        take_out(before);
        before->size += size_of(b);
        b = before;
    }
    block_t *next = after(b);
    if (is_free(next)) {
        take_out(next);
        b->size += size_of(next);
        next = after(b);
    }
    b->size |= IS_FREE;
    next->size |= PREV_FREE;
    next->prev_size = size_of(b);
    insert(b);
}

/* Used block b keeps size bytes; the rest, if a block fits in it, is freed */
static void
trim(block_t *b, size_t size)
{
    size_t rest = size_of(b) - size;
    if (rest < MIN_BLOCK) {
        after(b)->size &= ~PREV_FREE;
        return;
    }
    b->size = size | (b->size & PREV_FREE);
    block_t *tail = after(b);
    tail->size = rest;
    release(tail);
}

/* More memory from sbrk, for a block of size: false if there is none */
static bool
grow(size_t size)
{
    size_t wanted = size;
    if (size >= SMALL_BLOCK) /* a block of size's list: whole steps */
        wanted += ((size_t)1 << (highest_bit(size) - SL_LOG2)) - 1;
    if (wanted > SIZE_MAX - 2 * HEADER - PAGE)
        return false;
    size_t asked = (wanted + 2 * HEADER + ALIGN + PAGE - 1) & ~(PAGE - 1);
    if (asked < GROW_LEAST)
        asked = GROW_LEAST;
    char *got = sbrk((ptrdiff_t)asked);
    if (got == (char *)-1)
        return false;
    arena += asked;
    block_t *b;
    char    *end = got + asked;
    if (sentinel != NULL && got == (char *)sentinel + HEADER) {
        b = sentinel; /* keeps its PREV_FREE and prev_size */
        b->size = (size_t)(end - HEADER - (char *)b) | (b->size & PREV_FREE);
    } else {
        b = (block_t *)(((uintptr_t)got + ALIGN - 1) & ~(uintptr_t)(ALIGN - 1));
        b->size = (size_t)((end - HEADER - (char *)b)) & ~(ALIGN - 1);
    }
    sentinel = after(b);
    sentinel->size = 0;
    release(b);
    return true;
}

/* The block size for a request of n bytes; 0 if too large */
static size_t
block_size_for(size_t n)
{
    if (n > LARGEST - HEADER)
        return 0;
    size_t size = (n + HEADER + ALIGN - 1) & ~(ALIGN - 1);
    return size < MIN_BLOCK ? MIN_BLOCK : size;
}

/* A used block of at least size, under the lock; NULL without memory */
static block_t *
allocate(size_t size)
{
    block_t *b = find(size);
    if (b == NULL) {
        if (!grow(size))
            return NULL;
        b = find(size);
        if (b == NULL)
            return NULL;
    }
    take_out(b);
    b->size &= ~IS_FREE;
    trim(b, size);
    return b;
}

void *
malloc(size_t n)
{
    size_t size = block_size_for(n);
    if (size == 0) {
        errno = ENOMEM;
        return NULL;
    }
    MALLOC_LOCK();
    block_t *b = allocate(size);
    MALLOC_UNLOCK();
    if (b == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    return payload_of(b);
}

void
free(void *p)
{
    if (p == NULL)
        return;
    block_t *b = block_of(p);
    MALLOC_LOCK();
    if (!is_free(b)) /* freed twice: left as it is */
        release(b);
    MALLOC_UNLOCK();
}

void *
calloc(size_t count, size_t each)
{
    size_t n;
    if (__builtin_mul_overflow(count, each, &n)) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = malloc(n);
    if (p != NULL)
        memset(p, 0, n);
    return p;
}

void *
realloc(void *p, size_t n)
{
    if (p == NULL)
        return malloc(n);
    if (n == 0) {
        free(p);
        return NULL;
    }
    size_t size = block_size_for(n);
    if (size == 0) {
        errno = ENOMEM;
        return NULL;
    }
    block_t *b = block_of(p);
    MALLOC_LOCK();
    size_t had = size_of(b);
    if (size > had) {
        block_t *next = after(b);
        if (!is_free(next) || had + size_of(next) < size) {
            MALLOC_UNLOCK();
            void *moved = malloc(n);
            if (moved != NULL) {
                memcpy(moved, p, had - HEADER);
                free(p);
            }
            return moved;
        }
        take_out(next);
        b->size += size_of(next);
    }
    trim(b, size);
    MALLOC_UNLOCK();
    return p;
}

void *
memalign(size_t align, size_t n)
{
    if (align == 0 || (align & (align - 1)) != 0) {
        errno = EINVAL;
        return NULL;
    }
    if (align <= ALIGN)
        return malloc(n);
    size_t size = block_size_for(n);
    if (size == 0 || size > LARGEST - align - MIN_BLOCK) {
        errno = ENOMEM;
        return NULL;
    }
    MALLOC_LOCK();
    block_t *b = allocate(size + align + MIN_BLOCK);
    if (b == NULL) {
        MALLOC_UNLOCK();
        errno = ENOMEM;
        return NULL;
    }
    uintptr_t start = (uintptr_t)payload_of(b);
    if ((start & (align - 1)) != 0) {
        /* the front, at least MIN_BLOCK, becomes a free block of its own */
        uintptr_t aligned = (start + MIN_BLOCK + align - 1) & ~(uintptr_t)(align - 1);
        size_t    front = aligned - start;
        block_t  *moved = (block_t *)((char *)b + front);
        moved->size = (size_of(b) - front) | PREV_FREE;
        b->size = front | (b->size & PREV_FREE);
        release(b);
        b = moved;
    }
    trim(b, size);
    MALLOC_UNLOCK();
    return payload_of(b);
}

void *
aligned_alloc(size_t align, size_t n)
{
    return memalign(align, n);
}

int
posix_memalign(void **result, size_t align, size_t n)
{
    if (align < sizeof(void *) || (align & (align - 1)) != 0)
        return EINVAL;
    int   saved = errno;
    void *p = memalign(align, n);
    if (p == NULL) {
        int error = errno;
        errno = saved;
        return error;
    }
    *result = p;
    return 0;
}

void *
valloc(size_t n)
{
    return memalign(PAGE, n);
}

void *
pvalloc(size_t n)
{
    if (n > SIZE_MAX - PAGE) {
        errno = ENOMEM;
        return NULL;
    }
    return memalign(PAGE, (n + PAGE - 1) & ~(PAGE - 1));
}

size_t
malloc_usable_size(void *p)
{
    return p == NULL ? 0 : size_of(block_of(p)) - HEADER;
}

struct mallinfo
mallinfo(void)
{
    struct mallinfo info;
    memset(&info, 0, sizeof info);
    MALLOC_LOCK();
    info.arena = arena;
    info.ordblks = free_blocks;
    info.fordblks = free_bytes;
    info.uordblks = arena - free_bytes;
    MALLOC_UNLOCK();
    return info;
}

void
malloc_stats(void)
{
    struct mallinfo info = mallinfo();
    fprintf(stderr, "system bytes     = %10zu\n", info.arena);
    fprintf(stderr, "in use bytes     = %10zu\n", info.uordblks);
    fprintf(stderr, "free blocks      = %10zu\n", info.ordblks);
    fprintf(stderr, "free bytes       = %10zu\n", info.fordblks);
}

int
mallopt(int parameter, int value)
{
    (void)parameter;
    (void)value;
    return 0;
}

#ifdef QOS_MALLOC_HOST_TEST
/* Walks each region from its first block to its end (a header of size 0;
 * the last region's is the sentinel): whether blocks, flags, sizes and
 * lists agree; the number of free blocks counted, or -1 */
long
malloc_test_check(void *const *firsts, size_t regions)
{
    long   found = 0;
    size_t bytes = 0;
    for (size_t region = 0; region < regions; region++) {
        block_t *b = firsts[region];
        bool     before_free = false;
        while (size_of(b) != 0) {
            size_t size = size_of(b);
            if (size < MIN_BLOCK || (size & (ALIGN - 1)) != 0)
                return -1;
            if (((b->size & PREV_FREE) != 0) != before_free)
                return -1;
            if (before_free && is_free(b))
                return -1; /* two free blocks side by side */
            if (is_free(b)) {
                unsigned first_level, second_level;
                list_of(size, &first_level, &second_level);
                block_t *in = lists[first_level][second_level];
                while (in != NULL && in != b)
                    in = links_of(in)->next;
                if (in == NULL || after(b)->prev_size != size)
                    return -1;
                found++;
                bytes += size;
            }
            before_free = is_free(b);
            b = after(b);
        }
        if (((b->size & PREV_FREE) != 0) != before_free || is_free(b))
            return -1;
        if (region + 1 == regions && b != sentinel)
            return -1;
    }
    if ((size_t)found != free_blocks || bytes != free_bytes)
        return -1;
    return found;
}
#endif
