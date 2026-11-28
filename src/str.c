/* str.c: error names, the tt_str buffer and the bounded copy. */
#include "tagteam/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *tt_strerror(int err) {
    switch (err) {
    case TT_OK: return "ok";
    case TT_ENOMEM: return "out of memory";
    case TT_EINVAL: return "invalid argument";
    case TT_EIO: return "input/output error";
    case TT_ENOENT: return "not found";
    case TT_ECONFIG: return "configuration error";
    case TT_ETOOBIG: return "value too large";
    case TT_ESPAWN: return "cannot start process";
    case TT_ETIMEOUT: return "timeout";
    case TT_ESTATE: return "invalid state";
    case TT_EPARSE: return "parse error";
    default: return "unknown error";
    }
}

void tt_str_init(tt_str *s) {
    s->p = NULL;
    s->len = 0;
    s->cap = 0;
}

void tt_str_free(tt_str *s) {
    free(s->p);
    tt_str_init(s);
}

void tt_str_clear(tt_str *s) {
    s->len = 0;
    if (s->p != NULL)
        s->p[0] = '\0';
}

const char *tt_str_cstr(const tt_str *s) {
    return s->p != NULL ? s->p : "";
}

int tt_str_reserve(tt_str *s, size_t extra) {
    if (extra > SIZE_MAX - s->len - 1)
        return TT_ETOOBIG;
    size_t need = s->len + extra + 1;
    if (need <= s->cap)
        return TT_OK;
    size_t cap = s->cap != 0 ? s->cap : 64;
    while (cap < need)
        cap = cap > SIZE_MAX / 2 ? need : cap * 2;
    char *p = realloc(s->p, cap);
    if (p == NULL)
        return TT_ENOMEM;
    if (s->p == NULL)
        p[0] = '\0';
    s->p = p;
    s->cap = cap;
    return TT_OK;
}

int tt_str_append(tt_str *s, const char *data, size_t n) {
    int rc = tt_str_reserve(s, n);
    if (rc != TT_OK)
        return rc;
    if (n > 0)
        memcpy(s->p + s->len, data, n);
    s->len += n;
    s->p[s->len] = '\0';
    return TT_OK;
}

int tt_str_appendz(tt_str *s, const char *z) {
    return tt_str_append(s, z, strlen(z));
}

int tt_str_vappendf(tt_str *s, const char *fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0)
        return TT_EINVAL;
    int rc = tt_str_reserve(s, (size_t)n);
    if (rc != TT_OK)
        return rc;
    vsnprintf(s->p + s->len, (size_t)n + 1, fmt, ap);
    s->len += (size_t)n;
    return TT_OK;
}

int tt_str_appendf(tt_str *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int rc = tt_str_vappendf(s, fmt, ap);
    va_end(ap);
    return rc;
}

int tt_copy(char *dst, size_t dstsize, const char *src) {
    if (dstsize == 0)
        return TT_ETOOBIG;
    size_t n = strlen(src);
    if (n < dstsize) {
        memcpy(dst, src, n + 1);
        return TT_OK;
    }
    memcpy(dst, src, dstsize - 1);
    dst[dstsize - 1] = '\0';
    return TT_ETOOBIG;
}
