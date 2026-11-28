/* test_arena.c: tests for the arena allocator. */
#include "tagteam/util.h"
#include "t.h"

#include <stdint.h>

static void allocations_are_aligned(void) {
    tt_arena a = {0};
    for (size_t n = 1; n < 40; n++) {
        void *p = tt_arena_alloc(&a, n);
        T_CHECK(p != NULL);
        T_EQ_INT((uintptr_t)p % _Alignof(max_align_t), 0);
    }
    tt_arena_free(&a);
    T_CHECK(a.head == NULL);
}

static void large_allocation_works(void) {
    tt_arena a = {0};
    char *p = tt_arena_alloc(&a, 1u << 20);
    T_CHECK(p != NULL);
    p[(1u << 20) - 1] = 'x';
    char *q = tt_arena_alloc(&a, 16);
    T_CHECK(q != NULL && q != p);
    tt_arena_free(&a);
}

static void strdup_copies(void) {
    tt_arena a = {0};
    char src[] = "tagteam";
    char *d = tt_arena_strdup(&a, src);
    src[0] = 'B';
    T_EQ_STR(d, "tagteam");
    T_EQ_STR(tt_arena_strndup(&a, "abcdef", 3), "abc");
    tt_arena_free(&a);
}

static void calloc_zeroes_and_checks_overflow(void) {
    tt_arena a = {0};
    int *v = tt_arena_calloc(&a, 8, sizeof *v);
    T_CHECK(v != NULL);
    int sum = 0;
    for (int i = 0; i < 8; i++)
        sum += v[i];
    T_EQ_INT(sum, 0);
    T_CHECK(tt_arena_calloc(&a, SIZE_MAX / 2, 4) == NULL);
    tt_arena_free(&a);
}

void suite_arena(void) {
    T_RUN(allocations_are_aligned);
    T_RUN(large_allocation_works);
    T_RUN(strdup_copies);
    T_RUN(calloc_zeroes_and_checks_overflow);
}
