#ifndef COMMAND_SERIALIZE_H
#define COMMAND_SERIALIZE_H

#include <stdbool.h>
#include <stddef.h>
#include "util/macros.h"
#include "util/string.h"
#include "util/string-view.h"

void string_append_escaped_arg_sv(String *s, StringView arg, bool escape_tilde) NONNULL_ARGS;
size_t string_insert_escaped_args_nl(String *s, size_t pos, StringView lines) NONNULL_ARGS;

static inline void string_append_escaped_arg(String *s, const char *arg, bool escape_tilde)
{
    string_append_escaped_arg_sv(s, strview(arg), escape_tilde);
}

#endif
