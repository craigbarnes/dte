#include "build-defs.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "load-save.h"
#include "block.h"
#include "convert.h"
#include "encoding.h"
#include "util/debug.h"
#include "util/fd.h"
#include "util/list.h"
#include "util/log.h"
#include "util/numtostr.h"
#include "util/path.h"
#include "util/str-util.h"
#include "util/time-util.h"
#include "util/xadvise.h"
#include "util/xreadwrite.h"
#include "util/xstring.h"

static bool decode_and_add_blocks (
    Buffer *buffer,
    const GlobalOptions *gopts,
    StringView text,
    size_t *longest_line
) {
    EncodingType bom_type = detect_encoding_from_bom(text);
    if (!buffer->encoding && bom_type != UNKNOWN_ENCODING) {
        const char *enc = encoding_from_type(bom_type);
        if (!conversion_supported_by_iconv(enc, "UTF-8")) {
            // TODO: Use error_msg() and return false here?
            LOG_NOTICE("file has %s BOM, but conversion unsupported", enc);
            enc = encoding_from_type(UTF8);
        }
        buffer_set_encoding(buffer, enc, gopts->utf8_bom);
    }

    // Skip BOM only if it matches the specified file encoding
    if (bom_type != UNKNOWN_ENCODING && bom_type == lookup_encoding(buffer->encoding)) {
        const ByteOrderMark *bom = get_bom_for_encoding(bom_type);
        if (bom) {
            strview_remove_prefix(&text, bom->len);
            buffer->bom = true;
        }
    }

    if (!buffer->encoding) {
        buffer->encoding = encoding_from_type(UTF8);
        buffer->bom = gopts->utf8_bom;
    }

    return file_decoder_read(buffer, text, longest_line);
}

static void fixup_blocks(Buffer *buffer)
{
    if (list_empty(&buffer->blocks)) {
        Block *blk = block_new(1);
        list_insert_before(&blk->node, &buffer->blocks);
        return;
    }

    Block *lastblk = buffer_get_last_block(buffer);
    BUG_ON(!lastblk);
    size_t n = lastblk->size;
    if (n && lastblk->data[n - 1] != '\n') {
        // Incomplete lines are not allowed because they're special
        // cases and cause lots of trouble
        block_grow(lastblk, n + 1);
        lastblk->data[n] = '\n';
        lastblk->size++;
        lastblk->nl++;
        buffer->nl++;
    }
}

static bool update_file_info(FileInfo *info, const struct stat *st)
{
    *info = (FileInfo) {
        .size = st->st_size,
        .mode = st->st_mode,
        .gid = st->st_gid,
        .uid = st->st_uid,
        .dev = st->st_dev,
        .ino = st->st_ino,
        .mtime = *get_stat_mtime(st),
    };
    return true;
}

static bool buffer_stat(FileInfo *info, const char *filename)
{
    struct stat st;
    return !stat(filename, &st) && update_file_info(info, &st);
}

static bool buffer_fstat(FileInfo *info, int fd)
{
    struct stat st;
    return !fstat(fd, &st) && update_file_info(info, &st);
}

bool read_blocks (
    Buffer *buffer,
    const GlobalOptions *gopts,
    int fd,
    size_t *longest_line
) {
    const size_t map_size = 64 * 1024;
    size_t size = buffer->file.size;
    char *text = NULL;
    bool mapped = false;
    bool ret = false;

    if (size >= map_size) {
        // NOTE: size must be greater than 0
        text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (text != MAP_FAILED) {
            advise_sequential(text, size);
            mapped = true;
            goto decode;
        }
        LOG_ERRNO("mmap() failed");
        text = NULL;
    }

    if (likely(size > 0)) {
        text = malloc(size);
        if (unlikely(!text)) {
            goto error;
        }
        ssize_t rc = xread_all(fd, text, size);
        if (unlikely(rc < 0)) {
            goto error;
        }
        size = rc;
    } else {
        // st_size is zero for some files in /proc
        size_t alloc = map_size;
        BUG_ON(!IS_POWER_OF_2(alloc));
        text = malloc(alloc);
        if (unlikely(!text)) {
            goto error;
        }
        size_t pos = 0;
        while (1) {
            ssize_t rc = xread_all(fd, text + pos, alloc - pos);
            if (rc < 0) {
                goto error;
            }
            if (rc == 0) {
                break;
            }
            pos += rc;
            if (pos == alloc) {
                size_t new_alloc = alloc << 1;
                if (unlikely(alloc >= new_alloc)) {
                    errno = EOVERFLOW;
                    goto error;
                }
                alloc = new_alloc;
                char *new_text = realloc(text, alloc);
                if (unlikely(!new_text)) {
                    goto error;
                }
                text = new_text;
            }
        }
        size = pos;
    }

decode:
    ret = decode_and_add_blocks(buffer, gopts, string_view(text, size), longest_line);

error:
    if (mapped) {
        int r = munmap(text, size); // Can only fail due to usage error
        LOG_ERRNO_ON(r, "munmap");
    } else {
        free(text);
    }

    if (ret) {
        fixup_blocks(buffer);
    }

    return ret;
}

static bool size_exceeds_limit ( // NOLINT(readability-function-size)
    ErrorBuffer *ebuf,
    const char *filename,
    const char *size_name,
    const char *limit_name,
    const char *extra_msg,
    uintmax_t size,
    uintmax_t limit
) {
    if (likely(!limit || size <= limit)) {
        return false;
    }

    char limit_str[PRECISE_FILESIZE_STR_MAX];
    char size_str[HRSIZE_MAX];
    filesize_to_str_precise(limit, limit_str);
    human_readable_size(size, size_str);

    error_msg (
        ebuf,
        "%s size (%s) exceeds '%s' option (%s)%s: %s",
        size_name, size_str, limit_name, limit_str, extra_msg, filename
    );

    return true;
}

bool load_buffer (
    Buffer *buffer,
    const char *filename,
    const GlobalOptions *gopts,
    ErrorBuffer *ebuf,
    bool must_exist
) {
    BUG_ON(buffer->abs_filename);
    BUG_ON(!list_empty(&buffer->blocks));

    int fd = xopen(filename, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        if (errno != ENOENT) {
            return error_msg(ebuf, "Error opening %s: %s", filename, strerror(errno));
        }
        if (must_exist) {
            return error_msg(ebuf, "File %s does not exist", filename);
        }
        if (!buffer->encoding) {
            buffer->encoding = encoding_from_type(UTF8);
            buffer->bom = gopts->utf8_bom;
        }
        Block *blk = block_new(1);
        list_insert_before(&blk->node, &buffer->blocks);
        return true;
    }

    FileInfo *info = &buffer->file;
    if (!buffer_fstat(info, fd)) {
        error_msg(ebuf, "fstat failed on %s: %s", filename, strerror(errno));
        goto error;
    }
    if (!S_ISREG(info->mode)) {
        error_msg(ebuf, "Not a regular file %s", filename);
        goto error;
    }

    if (unlikely(info->size < 0)) {
        error_msg(ebuf, "Invalid file size: %jd", (intmax_t)info->size);
        goto error;
    }

    uintmax_t size = info->size;
    uintmax_t fslimit = gopts->filesize_limit;
    if (size_exceeds_limit(ebuf, filename, "File", "filesize-limit", "", size, fslimit)) {
        goto error;
    }

    size_t longest_line;
    if (!read_blocks(buffer, gopts, fd, &longest_line)) {
        error_msg(ebuf, "Error reading %s: %s", filename, strerror(errno));
        goto error;
    }

    static const char msg[] = ", setting syntax=false";
    uintmax_t sslimit = gopts->syntax_size_limit;
    uintmax_t sllimit = gopts->syntax_line_limit;
    if (
        buffer->options.syntax
        && (
            size_exceeds_limit(ebuf, filename, "File", "syntax-size-limit", msg, size, sslimit)
            || size_exceeds_limit(ebuf, filename, "Longest line", "syntax-line-limit", msg, longest_line, sllimit)
        )
    ) {
        buffer->options.syntax = false;
    }

    BUG_ON(!buffer->encoding);
    xclose(fd);
    return true;

error:
    xclose(fd);
    return false;
}

static bool write_buffer(const Buffer *buffer, const FileSaveContext *ctx, int fd)
{
    ErrorBuffer *ebuf = ctx->ebuf;
    FileEncoder enc = file_encoder(ctx->encoding, ctx->crlf, fd);
    size_t size = 0;

    if (unlikely(ctx->write_bom)) {
        const EncodingType type = lookup_encoding(ctx->encoding);
        const ByteOrderMark *bom = get_bom_for_encoding(type);
        if (likely(bom)) {
            if (xwrite_all(fd, bom->bytes, bom->len) < 0) {
                file_encoder_free(&enc);
                return error_msg_errno(ebuf, "write");
            }
            size += bom->len;
        }
    }

    const Block *blk;
    block_for_each(blk, &buffer->blocks) {
        StringView sv = string_view(blk->data, blk->size);
        ssize_t rc = file_encoder_write(&enc, sv, blk->nl);
        if (rc < 0) {
            file_encoder_free(&enc);
            return error_msg_errno(ebuf, "write");
        }
        size += rc;
    }

    size_t nr_errors = file_encoder_get_nr_errors(&enc);
    file_encoder_free(&enc);
    if (nr_errors > 0) {
        // Any real error hides this message
        error_msg (
            ebuf,
            "Warning: %zu non-reversible character conversion%s; file saved",
            nr_errors,
            (nr_errors > 1) ? "s" : ""
        );
    }

    // Need to truncate if writing to existing file
    if (xftruncate(fd, size)) {
        return error_msg_errno(ebuf, "ftruncate");
    }

    return true;
}

static int xmkstemp_cloexec(char *path_template)
{
    int fd;
#if HAVE_MKOSTEMP
    do {
        fd = mkostemp(path_template, O_CLOEXEC);
    } while (unlikely(fd == -1 && errno == EINTR));
    return fd;
#endif

    do {
        fd = mkstemp(path_template); // NOLINT(*-unsafe-functions)
    } while (unlikely(fd == -1 && errno == EINTR));

    if (fd == -1) {
        return fd;
    }

    if (unlikely(!fd_set_cloexec(fd, true))) {
        xclose(fd);
        return -1;
    }

    return fd;
}

static int tmp_file (
    const char *filename,
    const FileInfo *info,
    mode_t new_file_mode,
    char *buf,
    size_t buflen
) {
    if (str_has_prefix(filename, "/tmp/")) {
        // Don't use temporary file when saving file in /tmp because crontab
        // command doesn't like the file to be replaced
        return -1;
    }

    const StringView dir = path_slice_dirname(filename);
    const StringView base = path_slice_basename(strview(filename));
    size_t required_buflen = dir.length + base.length + sizeof("/.tmp..XXXXXX");

    if (unlikely(buflen < required_buflen)) {
        LOG_ERROR("%s() buffer of size %zu insufficient", __func__, buflen);
        buf[0] = '\0';
        return -1;
    }

    // "<dir>/.tmp.<base>.XXXXXX"
    xmempcpy4 (
        buf,
        dir.data, dir.length,
        STRN("/.tmp."),
        base.data, base.length,
        STRN(".XXXXXX") + 1
    );

    int fd = xmkstemp_cloexec(buf);
    if (fd == -1) {
        // No write permission to the directory?
        LOG_ERRNO("xmkstemp_cloexec() failed");
        buf[0] = '\0';
        return -1;
    }

    if (!info->mode) {
        // New file
        if (xfchmod(fd, new_file_mode) != 0) {
            LOG_WARNING("failed to set file mode: %s", strerror(errno));
        }
        return fd;
    }

    // Preserve ownership and mode of the original file if possible
    if (xfchown(fd, info->uid, info->gid) != 0) {
        LOG_WARNING("failed to preserve file ownership: %s", strerror(errno));
    }
    if (xfchmod(fd, info->mode) != 0) {
        LOG_WARNING("failed to preserve file mode: %s", strerror(errno));
    }

    return fd;
}

bool save_buffer(Buffer *buffer, const char *filename, const FileSaveContext *ctx)
{
    ErrorBuffer *ebuf = ctx->ebuf;
    BUG_ON(!ctx->encoding);
    char tmp[8192];
    tmp[0] = '\0';
    int fd = -1;

    if (ctx->hardlinks) {
        LOG_INFO("target file has hard links; writing in-place");
    } else {
        // Try to use temporary file (safer)
        fd = tmp_file(filename, &buffer->file, ctx->new_file_mode, tmp, sizeof(tmp));
    }

    if (fd < 0) {
        // Overwrite the original file directly (if it exists).
        // Ownership is preserved automatically if the file exists.
        mode_t mode = buffer->file.mode;
        if (mode == 0) {
            // New file
            mode = ctx->new_file_mode;
        }
        fd = xopen(filename, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, mode);
        if (fd < 0) {
            return error_msg_errno(ebuf, "open");
        }
    }

    if (!write_buffer(buffer, ctx, fd)) {
        goto error;
    }

    if (buffer->options.fsync && xfsync(fd) != 0) {
        error_msg_errno(ebuf, "fsync");
        goto error;
    }

    SystemErrno err = xclose(fd);
    fd = -1;
    if (err != 0) {
        error_msg(ebuf, "close: %s", strerror(err));
        goto error;
    }

    if (tmp[0] && rename(tmp, filename)) {
        error_msg_errno(ebuf, "rename");
        goto error;
    }

    buffer_stat(&buffer->file, filename);
    return true;

error:
    xclose(fd);
    if (tmp[0]) {
        int r = unlink(tmp);
        LOG_ERRNO_ON(r, "unlink");
    } else {
        // Not using temporary file, therefore mtime may have changed.
        // Update stat to avoid "File has been modified by someone else"
        // error later when saving the file again.
        buffer_stat(&buffer->file, filename);
    }
    return false;
}
