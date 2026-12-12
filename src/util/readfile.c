#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "readfile.h"
#include "debug.h"
#include "xreadwrite.h"

static ssize_t fd_get_filesize(int fd, size_t size_limit)
{
    struct stat st;
    if (unlikely(fstat(fd, &st) == -1)) {
        return -1;
    }

    if (unlikely(S_ISDIR(st.st_mode))) {
        errno = EISDIR;
        return -1;
    }

    off_t size = st.st_size;
    size_limit = size_limit ? MIN(size_limit, SSIZE_MAX) : SSIZE_MAX;
    if (unlikely(size > size_limit)) {
        errno = EFBIG;
        return -1;
    }

    return st.st_size;
}

// Read the contents of a file into memory, if smaller than `size_limit`
ssize_t read_file(const char *filename, char **bufp, size_t size_limit)
{
    *bufp = NULL;
    int fd = xopen(filename, O_RDONLY | O_CLOEXEC, 0);
    if (fd == -1) {
        return -1;
    }

    ssize_t size = fd_get_filesize(fd, size_limit);
    if (unlikely(size < 0)) {
        goto error;
    }

    char *buf = malloc(size + 1);
    if (unlikely(!buf)) {
        goto error;
    }

    ssize_t r = xread_all(fd, buf, size);
    if (unlikely(r < 0)) {
        free(buf);
        goto error;
    }

    buf[r] = '\0';
    *bufp = buf;
    xclose(fd);
    return r;

error:
    xclose(fd);
    return -1;
}

// Like read_file(), but writing into `buf` instead of allocating a buffer
ssize_t buf_read_file(const char *filename, char *buf, size_t bufsize)
{
    BUG_ON(bufsize == 0 || bufsize >= SSIZE_MAX);

    int fd = xopen(filename, O_RDONLY | O_CLOEXEC, 0);
    if (fd == -1) {
        return -1;
    }

    ssize_t size = fd_get_filesize(fd, bufsize);
    ssize_t r = likely(size >= 0) ? xread_all(fd, buf, size) : -1;
    xclose(fd);
    return r;
}
