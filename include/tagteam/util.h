/* util.h: error codes, the tt_str buffer and bounded string helpers.
 *
 * Each function returns TT_OK (0) for success or a negative tt_err code.
 */
#ifndef TAGTEAM_UTIL_H
#define TAGTEAM_UTIL_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef enum tt_err {
    TT_OK = 0,
    TT_ENOMEM = -1,
    TT_EINVAL = -2,
    TT_EIO = -3,
    TT_ENOENT = -4,
    TT_ECONFIG = -5,
    TT_ETOOBIG = -6,
    TT_ESPAWN = -7,
    TT_ETIMEOUT = -8,
    TT_ESTATE = -9,
    TT_EPARSE = -10
} tt_err;

/* A short English name for an error code. */
const char *tt_strerror(int err);

/* A growable byte string. After each successful operation, p[len] == '\0'.
 * An empty, initialized tt_str has p == NULL; use tt_str_cstr() to read it. */
typedef struct tt_str {
    char *p;
    size_t len;
    size_t cap;
} tt_str;

void tt_str_init(tt_str *s);
void tt_str_free(tt_str *s);
void tt_str_clear(tt_str *s);
const char *tt_str_cstr(const tt_str *s);
int tt_str_reserve(tt_str *s, size_t extra);
int tt_str_append(tt_str *s, const char *data, size_t n);
int tt_str_appendz(tt_str *s, const char *z);
int tt_str_appendf(tt_str *s, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
int tt_str_vappendf(tt_str *s, const char *fmt, va_list ap)
    __attribute__((format(printf, 2, 0)));

/* Copy src into dst (size dstsize, NUL included). Returns TT_ETOOBIG and
 * a truncated, NUL-terminated dst if src does not fit. */
int tt_copy(char *dst, size_t dstsize, const char *src);

/* A random UUID v4 ("xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx") from /dev/urandom. */
int tt_uuid4(char out[37]);

/* An arena: many small allocations, one free. Allocations are aligned
 * for any type. A zeroed tt_arena is a valid empty arena. */
typedef struct tt_arena_block tt_arena_block;
typedef struct tt_arena {
    tt_arena_block *head;
} tt_arena;

void *tt_arena_alloc(tt_arena *a, size_t n);
void *tt_arena_calloc(tt_arena *a, size_t count, size_t size);
char *tt_arena_strndup(tt_arena *a, const char *s, size_t n);
char *tt_arena_strdup(tt_arena *a, const char *s);
void tt_arena_free(tt_arena *a);

#endif
