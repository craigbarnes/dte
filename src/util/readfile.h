#ifndef UTIL_READFILE_H
#define UTIL_READFILE_H

#include <sys/types.h>
#include "macros.h"

ssize_t read_file(const char *filename, char **bufp, size_t size_limit) NONNULL_ARGS WARN_UNUSED_RESULT READONLY(1) WRITEONLY(2);
ssize_t buf_read_file(const char *filename, char *buf, size_t bufsize) NONNULL_ARGS WARN_UNUSED_RESULT READONLY(1) WRITEONLY(2, 3);

#endif
