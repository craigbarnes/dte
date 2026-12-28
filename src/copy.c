#include "copy.h"
#include "block-iter.h"
#include "change.h"
#include "command/args.h"
#include "command/error.h"
#include "editor.h"
#include "insert.h"
#include "move.h"
#include "selection.h"
#include "terminal/osc52.h"

// Takes ownership of `owned`, if non-NULL, or otherwise only uses `text`
static void do_copy (
    EditorState *e,
    const CommandArgs *a,
    StringView text,
    String *owned,
    bool line_copy
) {
    static const FlagMapping map[] = {
        {'b', TCOPY_CLIPBOARD},
        {'p', TCOPY_PRIMARY},
    };

    TermCopyFlags flags = cmdargs_convert_flags(a, map, ARRAYLEN(map));
    bool internal = cmdargs_has_flag(a, 'i') || flags == 0;
    bool osc52 = flags && (e->terminal.features & TFLAG_OSC52_COPY);

    if (osc52 && !term_osc52_copy(&e->terminal.obuf, text, flags)) {
        error_msg_errno(&e->err, "OSC 52 copy failed");
    }

    if (!internal) {
        if (owned) {
            string_free(owned);
        }
        return;
    }

    char *buf = owned ? string_steal_cstring(owned) : strview_clone_cstring(text);
    Clipboard *clip = &e->clipboard;
    BUG_ON(text.length && !buf);
    free(clip->buf);
    clip->buf = buf; // Takes ownership
    clip->len = text.length;
    clip->is_lines = line_copy;
}

void copy(EditorState *e, const CommandArgs *a, StringView text, bool line_copy)
{
    do_copy(e, a, text, NULL, line_copy);
}

// Takes ownership of text
void copy_owned(EditorState *e, const CommandArgs *a, String *text, bool line_copy)
{
    do_copy(e, a, strview_from_string(text), text, line_copy);
}

void paste(Clipboard *clip, View *view, PasteLinesType type, bool move_after)
{
    if (clip->len == 0) {
        return;
    }

    BUG_ON(!clip->buf);
    StringView text = string_view(clip->buf, clip->len);

    if (!clip->is_lines || type == PASTE_LINES_INLINE) {
        insert_text(view, text, move_after);
        return;
    }

    size_t del_count = 0;
    if (view->selection) {
        del_count = prepare_selection(view);
        unselect(view);
    }

    const long x = view_get_preferred_x(view);
    if (!del_count) {
        if (type == PASTE_LINES_BELOW_CURSOR) {
            block_iter_eat_line(&view->cursor);
        } else {
            BUG_ON(type != PASTE_LINES_ABOVE_CURSOR);
            block_iter_bol(&view->cursor);
        }
    }

    buffer_replace_bytes(view, del_count, text);

    if (move_after) {
        block_iter_skip_bytes(&view->cursor, clip->len);
    } else {
        // Try to keep cursor column
        move_to_preferred_x(view, x);
    }

    // New preferred_x
    view_reset_preferred_x(view);
}
