#ifndef SYNTAX_MERGE_H
#define SYNTAX_MERGE_H

#include "syntax/color.h"
#include "syntax/syntax.h"
#include "util/macros.h"
#include "util/string-view.h"

typedef struct {
    Syntax *subsyn;
    State *return_state;
    StringView delim;
} SyntaxMerge;

State *merge_syntax(Syntax *syn, SyntaxMerge *m, const StyleMap *styles) NONNULL_ARGS_AND_RETURN;

#endif
