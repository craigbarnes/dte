#ifndef COPY_H
#define COPY_H

#include <stdbool.h>
#include <stddef.h>
#include "command/run.h"
#include "util/macros.h"
#include "util/string-view.h"
#include "util/string.h"
#include "view.h"

typedef struct {
    char NONSTRING *buf;
    size_t len;
    bool is_lines;
} Clipboard;

typedef enum {
    PASTE_LINES_BELOW_CURSOR,
    PASTE_LINES_ABOVE_CURSOR,
    PASTE_LINES_INLINE,
} PasteLinesType;

struct EditorState;

void copy(struct EditorState *e, const CommandArgs *a, StringView text, bool line_copy) NONNULL_ARGS;
void copy_owned(struct EditorState *e, const CommandArgs *a, String *text, bool line_copy) NONNULL_ARGS;
void paste(Clipboard *clip, View *view, PasteLinesType type, bool move_after) NONNULL_ARGS;

#endif
