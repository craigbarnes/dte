#include <string.h>
#include "edit.h"
#include "block.h"
#include "buffer.h"
#include "syntax/highlight.h"
#include "util/debug.h"
#include "util/list.h"
#include "util/xmalloc.h"

enum {
    BLOCK_EDIT_SIZE = 512
};

static void sanity_check_blocks(const View *view, bool check_newlines)
{
    if (!DEBUG_ASSERTIONS_ENABLED) {
        return;
    }

    // NOLINTBEGIN(bugprone-assert-side-effect)
    const Buffer *buffer = view->buffer;
    const Block *blk = buffer_get_first_block(buffer);
    const Block *cursor_blk = view->cursor.blk;
    BUG_ON(list_empty(&buffer->blocks));
    BUG_ON(view->cursor.offset > cursor_blk->size);

    if (blk->size == 0) {
        // The only time a zero-sized block is valid is when it's the
        // first and only block
        BUG_ON(block_has_next(blk, &buffer->blocks));
        BUG_ON(block_has_prev(blk, &buffer->blocks));
        BUG_ON(cursor_blk != blk);
        block_sanity_check(blk);
        return;
    }

    unsigned int cursor_seen = 0;
    block_for_each(blk, &buffer->blocks) {
        block_sanity_check(blk);
        cursor_seen += (blk == cursor_blk);
        BUG_ON(blk->size == 0);

        // Non-empty blocks must ALWAYS end with a newline, since
        // lines MAY NOT straddle multiple blocks
        BUG_ON(check_newlines && blk->data[blk->size - 1] != '\n');
        BUG_ON(blk->nl < 1);
        BUG_ON(DEBUG > 2 && count_nl(blk->data, blk->size) != blk->nl);
    }

    BUG_ON(cursor_seen != 1);
    // NOLINTEND(bugprone-assert-side-effect)
}

static size_t copy_count_nl(char *dst, const char *src, size_t len)
{
    size_t nl = 0;
    for (size_t i = 0; i < len; i++) {
        dst[i] = src[i];
        if (src[i] == '\n') {
            nl++;
        }
    }
    return nl;
}

static size_t insert_to_current(BlockIter *cursor, StringView text)
{
    Block *blk = cursor->blk;
    size_t offset = cursor->offset;
    size_t size = blk->size + text.length;
    block_grow(blk, size);
    memmove(blk->data + offset + text.length, blk->data + offset, blk->size - offset);
    size_t nl = copy_count_nl(blk->data + offset, text.data, text.length);
    blk->nl += nl;
    blk->size = size;
    return nl;
}

/*
 * Determine the size of the next Block. It ends at the last newline
 * within the first BLOCK_EDIT_SIZE bytes, or at the first newline
 * beyond them if the first line extends past that point.
 * The text is provided as three consecutive parts, searched in order.
 */
static size_t next_block_size(const StringView parts[static 3], size_t remaining)
{
    if (remaining <= BLOCK_EDIT_SIZE) {
        return remaining;
    }

    size_t base = 0; // Offset of parts[i] within the concatenation
    size_t size = 0; // End offset of the last newline found within BLOCK_EDIT_SIZE

    for (size_t i = 0; i < 3; i++) {
        StringView part = parts[i];
        size_t fit = MIN(part.length, BLOCK_EDIT_SIZE - MIN(base, BLOCK_EDIT_SIZE));
        ssize_t nl = strview_memrchr_idx(string_view(part.data, fit), '\n');
        if (nl >= 0) {
            size = base + nl + 1;
        }

        if (!size) {
            // No newline is within the first BLOCK_EDIT_SIZE bytes.
            // Search beyond this part's in-range portion for the first line's
            // newline; if it's in a later part, the loop continues there.
            nl = strview_memchr_idx(strview_suffix(part, fit), '\n');
            if (nl >= 0) {
                return base + fit + nl + 1;
            }
        }

        base += part.length;
        if (size && base >= BLOCK_EDIT_SIZE) {
            break;
        }
    }

    BUG_ON(!size);
    return size;
}

/*
 * Combine current block and new data into smaller blocks:
 *
 * • Block _must_ contain whole lines
 * • Block _must_ contain at least one line
 * • Preferred maximum size of block is BLOCK_EDIT_SIZE
 * • Size of any block can be larger than BLOCK_EDIT_SIZE only if there's
 *   a very long line
 */
static size_t split_and_insert(BlockIter *cursor, StringView insertion)
{
    Block *blk = cursor->blk;
    ListHead *prev_node = blk->node.prev;
    size_t offset = cursor->offset;

    // Data not yet copied into a new block, in order
    StringView parts[] = {
        string_view(blk->data, offset),
        insertion,
        strview_from_slice(blk->data, offset, blk->size),
    };

    size_t remaining = blk->size + insertion.length;
    size_t nl_added = 0;

    while (remaining) {
        const size_t size = next_block_size(parts, remaining);
        Block *new = block_new(size);
        size_t copied = 0;
        for (size_t i = 0; i < ARRAYLEN(parts); i++) {
            size_t count = MIN(size - copied, parts[i].length);
            new->nl += copy_count_nl(new->data + copied, parts[i].data, count);
            copied += strview_remove_prefix(&parts[i], count);
        }

        new->size = size;
        BUG_ON(copied != size);
        list_insert_before(&new->node, &blk->node);

        nl_added += new->nl;
        remaining -= size;
    }

    cursor->blk = BLOCK(prev_node->next);
    while (cursor->offset > cursor->blk->size) {
        cursor->offset -= cursor->blk->size;
        cursor->blk = block_next(cursor->blk);
    }

    nl_added -= blk->nl;
    block_free(blk);
    return nl_added;
}

static size_t insert_bytes(BlockIter *cursor, StringView bytes)
{
    // Blocks must contain whole lines.
    // Last char of `bytes` might not be a newline.
    block_iter_normalize(cursor);

    Block *blk = cursor->blk;
    size_t new_size = blk->size + bytes.length;
    if (new_size <= blk->alloc || new_size <= BLOCK_EDIT_SIZE) {
        return insert_to_current(cursor, bytes);
    }

    if (blk->nl <= 1 && !strview_memchr(bytes, '\n')) {
        // Can't split this possibly very long line.
        // insert_to_current() is much faster than split_and_insert().
        return insert_to_current(cursor, bytes);
    }

    return split_and_insert(cursor, bytes);
}

void do_insert(View *view, StringView text)
{
    Buffer *buffer = view->buffer;
    size_t nl = insert_bytes(&view->cursor, text);
    buffer->nl += nl;
    sanity_check_blocks(view, true);

    view_update_cursor_y(view);
    buffer_mark_lines_changed(buffer, view->cy, nl ? LONG_MAX : view->cy);
    if (buffer->syntax) {
        hl_insert(&buffer->line_start_states, view->cy, nl);
    }
}

static bool only_block(const Buffer *buffer, const Block *blk)
{
    const ListHead *head = &buffer->blocks;
    return !block_has_next(blk, head) && !block_has_prev(blk, head);
}

char *do_delete(View *view, size_t len, bool sanity_check_newlines)
{
    if (len == 0) {
        return NULL;
    }

    ListHead *saved_prev_node = NULL;
    Block *blk = view->cursor.blk;
    size_t offset = view->cursor.offset;
    if (!offset) {
        // The block where the cursor is can become empty and thus
        // may be deleted
        saved_prev_node = blk->node.prev;
    }

    Buffer *buffer = view->buffer;
    char *deleted = xmalloc(len);
    size_t pos = 0;
    size_t deleted_nl = 0;

    while (pos < len) {
        ListHead *next = blk->node.next;
        size_t avail = blk->size - offset;
        size_t count = MIN(len - pos, avail);
        char *ptr = blk->data + offset;
        size_t nl = copy_count_nl(deleted + pos, ptr, count);
        if (count < avail) {
            memmove(ptr, ptr + count, avail - count);
        }

        deleted_nl += nl;
        buffer->nl -= nl;
        blk->nl -= nl;
        blk->size -= count;
        if (!blk->size && !only_block(buffer, blk)) {
            block_free(blk);
        }

        offset = 0;
        pos += count;
        blk = BLOCK(next);
        BUG_ON(pos < len && next == &buffer->blocks);
    }

    if (saved_prev_node) {
        // Cursor was at beginning of a block that was possibly deleted
        if (saved_prev_node->next == &buffer->blocks) {
            view->cursor.blk = BLOCK(saved_prev_node);
            view->cursor.offset = view->cursor.blk->size;
        } else {
            view->cursor.blk = BLOCK(saved_prev_node->next);
        }
    }

    blk = view->cursor.blk;

    if (
        blk->size
        && blk->data[blk->size - 1] != '\n'
        && block_has_next(blk, &buffer->blocks)
    ) {
        Block *next = block_next(blk);
        size_t size = blk->size + next->size;
        block_grow(blk, size);
        memcpy(blk->data + blk->size, next->data, next->size);
        blk->size = size;
        blk->nl += next->nl;
        block_free(next);
    }

    sanity_check_blocks(view, sanity_check_newlines);

    view_update_cursor_y(view);
    buffer_mark_lines_changed(buffer, view->cy, deleted_nl ? LONG_MAX : view->cy);

    if (buffer->syntax) {
        hl_delete(&buffer->line_start_states, view->cy, deleted_nl);
    }

    return deleted;
}

char *do_replace(View *view, size_t del, StringView ins)
{
    BUG_ON(del == 0);
    BUG_ON(ins.length == 0);
    block_iter_normalize(&view->cursor);

    Block *blk = view->cursor.blk;
    size_t offset = view->cursor.offset;
    size_t avail = blk->size - offset;
    if (del >= avail) {
        goto slow;
    }

    size_t new_size = blk->size + ins.length - del;
    if (new_size > BLOCK_EDIT_SIZE) {
        // Should split
        if (blk->nl > 1 || strview_memchr(ins, '\n')) {
            // Most likely can be split
            goto slow;
        }
    }

    block_grow(blk, new_size);

    // Modification is limited to one block
    Buffer *buffer = view->buffer;
    char *ptr = blk->data + offset;
    char *deleted = xmalloc(del);
    size_t del_nl = copy_count_nl(deleted, ptr, del);
    blk->nl -= del_nl;
    buffer->nl -= del_nl;

    if (del != ins.length) {
        memmove(ptr + ins.length, ptr + del, avail - del);
    }

    size_t ins_nl = copy_count_nl(ptr, ins.data, ins.length);
    blk->nl += ins_nl;
    buffer->nl += ins_nl;
    blk->size = new_size;
    sanity_check_blocks(view, true);
    view_update_cursor_y(view);

    // If the number of inserted and removed bytes are the same, some
    // line(s) changed but the lines after them didn't move up or down
    long max = (del_nl == ins_nl) ? view->cy + del_nl : LONG_MAX;
    buffer_mark_lines_changed(buffer, view->cy, max);

    if (buffer->syntax) {
        hl_delete(&buffer->line_start_states, view->cy, del_nl);
        hl_insert(&buffer->line_start_states, view->cy, ins_nl);
    }

    return deleted;

slow:
    // The "sanity_check_newlines" argument of do_delete() is false here
    // because it may be removing a terminating newline that do_insert()
    // is going to insert again at a different position:
    deleted = do_delete(view, del, false);
    BUG_ON(!deleted); // do_delete() only returns NULL if len is 0
    do_insert(view, ins);
    return deleted;
}
