#ifndef UTIL_STRING_H
#define UTIL_STRING_H

#include <stddef.h>
#include <string.h>
#include "arith.h"
#include "bit.h"
#include "macros.h"
#include "str-util.h"
#include "string-view.h"
#include "unicode.h"
#include "xmalloc.h"

enum {
    STRING_ALLOC_MULTIPLE = 16,
};

typedef struct {
    char NONSTRING *buffer;
    size_t alloc;
    size_t len;
} String;

#define string_append_literal(s, x) string_append_buf(s, x, STRLEN(x))

size_t string_append_buf(String *s, const char *ptr, size_t len) NONNULL_ARG(1) NONNULL_ARG_IF_NONZERO_LENGTH(2, 3);
size_t string_insert_buf(String *s, size_t pos, const char *buf, size_t len) NONNULL_ARG(1) NONNULL_ARG_IF_NONZERO_LENGTH(3, 4);

static inline size_t string_size_round_up(size_t min_size)
{
    size_t size = next_multiple(min_size, STRING_ALLOC_MULTIPLE);
    return MAX(size, min_size); // See comment above next_multiple()
}

static inline size_t string_next_alloc_size(size_t alloc, size_t min_alloc)
{
    while (alloc < min_alloc) {
        alloc = string_size_round_up(xadd3(alloc, alloc / 2, 1));
    }
    return alloc;
}

static inline String string_new(size_t min_size)
{
    size_t size = string_size_round_up(min_size);
    return (String) {
        .buffer = size ? xmalloc(size) : NULL,
        .alloc = size,
        .len = 0,
    };
}

static inline String string_new_from_buf(const char *buf, size_t len)
{
    size_t alloc = string_size_round_up(len);
    return (String) {
        .buffer = len ? memcpy(xmalloc(alloc), buf, len) : NULL,
        .alloc = alloc,
        .len = len,
    };
}

static inline size_t string_append_string(String *s1, const String *s2)
{
    return string_append_buf(s1, s2->buffer, s2->len);
}

static inline size_t string_append_cstring(String *s, const char *cstr)
{
    return string_append_buf(s, cstr, strlen(cstr));
}

static inline size_t string_append_strview(String *s, StringView sv)
{
    return string_append_buf(s, sv.data, sv.length);
}

static inline size_t string_insert_string(String *s1, size_t pos, const String *s2)
{
    return string_insert_buf(s1, pos, s2->buffer, s2->len);
}

static inline size_t string_insert_strview(String *s, size_t pos, StringView sv)
{
    return string_insert_buf(s, pos, sv.data, sv.length);
}

static inline void string_replace_byte(String *s, char byte, char rep)
{
    strn_replace_byte(s->buffer, s->len, byte, rep);
}

static inline StringView strview_from_string(const String *s)
{
    return string_view(s->buffer, s->len);
}

static inline size_t string_clear(String *s)
{
    size_t oldlen = s->len;
    s->len = 0;
    return oldlen;
}

static inline bool string_has_prefix(const String *s, StringView prefix)
{
    return strview_has_sv_prefix(strview_from_string(s), prefix);
}

static inline bool string_has_suffix(const String *s, StringView suffix)
{
    return strview_has_sv_suffix(strview_from_string(s), suffix);
}

static inline bool string_remove_matching_suffix(String *s, StringView suffix)
{
    bool has_suffix = string_has_suffix(s, suffix);
    s->len -= has_suffix ? suffix.length : 0;
    return has_suffix;
}

static inline bool string_remove_trailing_lf_or_crlf(String *s)
{
    if (string_remove_matching_suffix(s, strview("\n"))) {
        string_remove_matching_suffix(s, strview("\r"));
        return true;
    }

    return false;
}

char *string_reserve_space(String *s, size_t more) NONNULL_ARGS_AND_RETURN;
void string_append_byte(String *s, unsigned char byte) NONNULL_ARGS;
size_t string_append_codepoint(String *s, CodePoint u) NONNULL_ARGS;
size_t string_insert_codepoint(String *s, size_t pos, CodePoint u) NONNULL_ARGS;
size_t string_append_memset(String *s, unsigned char byte, size_t len) NONNULL_ARGS;
void string_sprintf(String *s, const char *fmt, ...) PRINTF(2) NONNULL_ARGS;
char *string_steal_cstring(String *s) NONNULL_ARGS_AND_RETURN WARN_UNUSED_RESULT;
char *string_clone_cstring(const String *s) XSTRDUP WARN_UNUSED_RESULT;
const char *string_borrow_cstring(String *s) NONNULL_ARGS_AND_RETURN WARN_UNUSED_RESULT;
void string_remove(String *s, size_t pos, size_t len) NONNULL_ARGS;
void string_free(String *s) NONNULL_ARGS;

#endif
