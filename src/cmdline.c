#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cmdline.h"
#include "command/args.h"
#include "command/macro.h"
#include "commands.h"
#include "completion.h"
#include "copy.h"
#include "editor.h"
#include "exec.h"
#include "history.h"
#include "options.h"
#include "regexp.h"
#include "search.h"
#include "selection.h"
#include "terminal/osc52.h"
#include "util/ascii.h"
#include "util/bsearch.h"
#include "util/debug.h"
#include "util/log.h"
#include "util/utf8.h"

static void cmdline_delete(CommandLine *c)
{
    size_t pos = c->pos;
    if (pos == c->buf.len) {
        return;
    }

    u_get_char(c->buf.buffer, c->buf.len, &pos);
    string_remove(&c->buf, c->pos, pos - c->pos);
}

void cmdline_clear(CommandLine *c)
{
    string_clear(&c->buf);
    c->pos = 0;
    c->search_pos = NULL;
}

void cmdline_free(CommandLine *c)
{
    cmdline_clear(c);
    string_free(&c->buf);
    free(c->search_text);
    reset_completion(c);
}

static void set_text(CommandLine *c, StringView text)
{
    string_clear(&c->buf);
    c->pos = string_append_strview(&c->buf, text);
}

bool cmdline_set_text(CommandLine *c, const char *text)
{
    c->search_pos = NULL;
    set_text(c, strview(text));
    return true;
}

// Reset command completion and history search state (after cursor
// position or buffer is changed)
static bool cmdline_soft_reset(CommandLine *c)
{
    c->search_pos = NULL;
    maybe_reset_completion(c);
    return true;
}

static bool cmd_bol(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    e->cmdline.pos = 0;
    return cmdline_soft_reset(&e->cmdline);
}

static bool cmd_cancel(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    cmdline_clear(c);
    pop_input_mode(e);
    reset_completion(c);
    return true;
}

static bool cmd_clear(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    cmdline_clear(&e->cmdline);
    return true;
}

static bool cmd_copy(EditorState *e, const CommandArgs *a)
{
    static const FlagMapping map[] = {
        {'b', TCOPY_CLIPBOARD},
        {'p', TCOPY_PRIMARY},
    };

    Terminal *term = &e->terminal;
    TermCopyFlags flags = cmdargs_convert_flags(a, map, ARRAYLEN(map));
    bool internal = cmdargs_has_flag(a, 'i') || flags == 0;
    bool osc52 = flags && (term->features & TFLAG_OSC52_COPY);
    String *buf = &e->cmdline.buf;
    size_t len = buf->len;

    if (internal) {
        record_copy(&e->clipboard, string_clone_cstring(buf), len, false);
    }

    if (osc52) {
        bool ok = term_osc52_copy(&term->obuf, strview_from_string(buf), flags);
        LOG_ERRNO_ON(!ok, "term_osc52_copy");
    }

    return true;
}

static bool cmd_delete(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    cmdline_delete(c);
    return cmdline_soft_reset(c);
}

static bool cmd_delete_eol(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    c->buf.len = c->pos;
    return cmdline_soft_reset(c);
}

static size_t next_word_end(const char *buf, size_t len, size_t pos)
{
    while (pos < len && is_word_byte(buf[pos])) {
        pos++;
    }
    while (pos < len && !is_word_byte(buf[pos])) {
        pos++;
    }
    return pos;
}

static size_t prev_word_start(const char *buf, size_t pos)
{
    while (pos && !is_word_byte(buf[pos - 1])) {
        pos--;
    }
    while (pos && is_word_byte(buf[pos - 1])) {
        pos--;
    }
    return pos;
}

static bool cmd_delete_word(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    String *buf = &c->buf;
    if (c->pos == buf->len) {
        return true;
    }

    size_t end = next_word_end(buf->buffer, buf->len, c->pos);
    string_remove(buf, c->pos, end - c->pos);
    return cmdline_soft_reset(c);
}

static bool cmd_eol(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    c->pos = c->buf.len;
    return cmdline_soft_reset(c);
}

static bool cmd_erase(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    if (c->pos > 0) {
        u_prev_char(c->buf.buffer, &c->pos);
        cmdline_delete(c);
    }
    return cmdline_soft_reset(c);
}

static bool cmd_erase_bol(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    string_remove(&c->buf, 0, c->pos);
    c->pos = 0;
    return cmdline_soft_reset(c);
}

static bool cmd_erase_word(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    String *buf = &c->buf;
    size_t i = c->pos;
    if (i == 0) {
        return true;
    }

    // open /path/to/file^W => open /path/to/

    i = prev_word_start(buf->buffer, i);
    string_remove(buf, i, c->pos - i);
    c->pos = i;
    return cmdline_soft_reset(c);
}

static bool cmd_insert(EditorState *e, const CommandArgs *a)
{
    const char *str = a->args[0];
    size_t len = strlen(str);
    CommandLine *c = &e->cmdline;
    string_insert_buf(&c->buf, c->pos, str, len);
    c->pos += cmdargs_has_flag(a, 'm') ? len : 0;
    c->search_pos = NULL;
    return true;
}

static bool do_history_prev(const History *hist, CommandLine *c, bool prefix_search)
{
    if (!c->search_pos) {
        free(c->search_text);
        c->search_text = string_clone_cstring(&c->buf);
    }

    StringView prefix = strview(prefix_search ? c->search_text : "");
    if (history_search_forward(hist, &c->search_pos, prefix)) {
        BUG_ON(!c->search_pos);
        set_text(c, strview(c->search_pos->text));
    }

    maybe_reset_completion(c);
    return true;
}

static bool do_history_next(const History *hist, CommandLine *c, bool prefix_search)
{
    if (!c->search_pos) {
        goto out;
    }

    StringView prefix = strview(prefix_search ? c->search_text : "");
    if (history_search_backward(hist, &c->search_pos, prefix)) {
        BUG_ON(!c->search_pos);
        set_text(c, strview(c->search_pos->text));
    } else {
        set_text(c, strview(c->search_text));
        c->search_pos = NULL;
    }

out:
    maybe_reset_completion(c);
    return true;
}

static bool cmd_search_history_next(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    bool prefix_search = !cmdargs_has_flag(a, 'S');
    return do_history_next(&e->search_history, &e->cmdline, prefix_search);
}

static bool cmd_search_history_prev(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    bool prefix_search = !cmdargs_has_flag(a, 'S');
    return do_history_prev(&e->search_history, &e->cmdline, prefix_search);
}

static bool cmd_command_history_next(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    bool prefix_search = !cmdargs_has_flag(a, 'S');
    return do_history_next(&e->command_history, &e->cmdline, prefix_search);
}

static bool cmd_command_history_prev(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    bool prefix_search = !cmdargs_has_flag(a, 'S');
    return do_history_prev(&e->command_history, &e->cmdline, prefix_search);
}

static bool cmd_left(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    if (c->pos) {
        u_prev_char(c->buf.buffer, &c->pos);
    }
    return cmdline_soft_reset(c);
}

static bool cmd_paste(EditorState *e, const CommandArgs *a)
{
    const Clipboard *clip = &e->clipboard;
    const size_t len = clip->len;
    if (len == 0) {
        return true;
    }

    CommandLine *c = &e->cmdline;
    char newline_replacement = cmdargs_has_flag(a, 'n') ? ';' : ' ';
    string_insert_buf(&c->buf, c->pos, clip->buf, len);
    strn_replace_byte(c->buf.buffer + c->pos, len, '\n', newline_replacement);
    c->pos += cmdargs_has_flag(a, 'm') ? len : 0;
    return cmdline_soft_reset(c);
}

static bool cmd_right(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    if (c->pos < c->buf.len) {
        u_get_char(c->buf.buffer, c->buf.len, &c->pos);
    }
    return cmdline_soft_reset(c);
}

static bool cmd_toggle(EditorState *e, const CommandArgs *a)
{
    const char *option_name = a->args[0];
    bool global = cmdargs_has_flag(a, 'g');
    size_t nr_values = a->nr_args - 1;
    if (nr_values == 0) {
        return toggle_option(e, option_name, global, false);
    }

    char **values = a->args + 1;
    return toggle_option_values(e, option_name, global, false, values, nr_values);
}

static bool cmd_word_bwd(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    c->pos = prev_word_start(c->buf.buffer, c->pos);
    return cmdline_soft_reset(c);
}

static bool cmd_word_fwd(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    CommandLine *c = &e->cmdline;
    c->pos = next_word_end(c->buf.buffer, c->buf.len, c->pos);
    return cmdline_soft_reset(c);
}

static bool cmd_complete_next(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    complete_command_next(e);
    return true;
}

static bool cmd_complete_prev(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    complete_command_prev(e);
    return true;
}

static bool cmd_direction(EditorState *e, const CommandArgs *a)
{
    BUG_ON(a->nr_args);
    toggle_search_direction(&e->search);
    return true;
}

static bool cmd_exec(EditorState *e, const CommandArgs *a)
{
    CmdlineExecAction actions[3] = {CEXEC_TTY, CEXEC_TTY, CEXEC_TTY};
    ExecFlags exec_flags = 0;
    bool move_after_insertion = true;

    for (size_t i = 0, n = a->nr_flags, argidx = 0, fd; i < n; i++) {
        switch (a->flags[i]) {
            case 'e': fd = STDERR_FILENO; break;
            case 'i': fd = STDIN_FILENO; break;
            case 'o': fd = STDOUT_FILENO; break;
            case 'M': move_after_insertion = false; continue;
            case 'p': exec_flags |= EXECFLAG_PROMPT; continue;
            case 's': exec_flags |= EXECFLAG_QUIET; continue;
            case 't': exec_flags &= ~EXECFLAG_QUIET; continue;
            case 'n': exec_flags |= EXECFLAG_STRIP_NL; continue;
            default: BUG("unexpected flag"); return false;
        }
        const char *action_name = a->args[argidx++];
        CmdlineExecAction action = lookup_cmdline_exec_action(action_name, fd);
        if (unlikely(action == CEXEC_INVALID)) {
            LOG_INFO("exec: invalid action for -%c: '%s'", a->flags[i], action_name);
            return false;
        }
        actions[fd] = action;
    }

    if ((e->flags & EFLAG_HEADLESS) && !(exec_flags & EXECFLAG_QUIET)) {
        exec_flags |= EXECFLAG_QUIET;
    }

    const char **argv = (const char **)a->args + a->nr_flag_args;
    ssize_t outlen = handle_cmdline_exec(e, argv, actions, exec_flags);
    if (outlen < 0) {
        return false;
    }

    e->cmdline.pos += move_after_insertion ? outlen : 0;
    return outlen == 0 || cmdline_soft_reset(&e->cmdline);
}

static bool cmd_command_mode_accept(EditorState *e, const CommandArgs *a)
{
    CommandLine *c = &e->cmdline;
    reset_completion(c);
    pop_input_mode(e);

    const char *str = string_borrow_cstring(&c->buf);
    cmdline_clear(c);
    if (!cmdargs_has_flag(a, 'H') && str[0] != ' ') {
        // This is done before handle_command() because "command [text]"
        // can modify the contents of the command-line
        history_append(&e->command_history, str);
    }

    e->err.command_name = NULL;
    return handle_normal_command(e, str, true);
}

static bool cmd_search_mode_accept(EditorState *e, const CommandArgs *a)
{
    CommandLine *c = &e->cmdline;
    bool add_to_history = !cmdargs_has_flag(a, 'H');
    const char *pat = NULL;

    if (c->buf.len > 0) {
        String *s = &c->buf;
        if (cmdargs_has_flag(a, 'e')) {
            // Escape the regex; to match as plain text
            char *original = string_clone_cstring(s);
            size_t origlen = string_clear(s);
            string_append_escaped_regex(s, string_view(original, origlen));
            free(original);
        }

        pat = string_borrow_cstring(s);
        search_set_regexp(&e->search, pat);
        if (add_to_history) {
            history_append(&e->search_history, pat);
        }
    }

    SelectionType sel = handle_selection_flags(e->view, a);
    if (e->macro.recording) {
        bool reverse = e->search.reverse;
        macro_search_hook(&e->macro, strview(pat), sel, reverse, add_to_history);
    }

    SearchCaseSensitivity cs = e->options.case_sensitive_search;
    e->err.command_name = NULL;
    bool found = search_next(e->view, &e->search, &e->err, cs);
    cmdline_clear(c);
    pop_input_mode(e);
    return found;
}

enum {
    // Short aliases for CommandOptions:
    NA = 0,
    NFAA = CMDOPT_NO_FLAGS_AFTER_ARGS,
};

// Note that some of the `Command::flags` entries here aren't actually
// used in the `cmd` handler and are only included to mirror commands
// of the same name in normal mode. This is done as a convenience for
// allowing key binding commands like e.g. `bind -cns C-M-c 'copy -bk'`
// to be used, instead of needing 2 different commands (with and without
// the `-k` flag for normal vs. command/search modes).

static const Command common_cmds[] = {
    {"bol", "st", NA, 0, 0, cmd_bol}, // Ignored flags: s, t
    {"cancel", "", NA, 0, 0, cmd_cancel},
    {"clear", "Ii", NA, 0, 0, cmd_clear}, // Ignored flags: I, i
    {"copy", "bikp", NA, 0, 0, cmd_copy}, // Ignored flag: k
    {"delete", "", NA, 0, 0, cmd_delete},
    {"delete-eol", "n", NA, 0, 0, cmd_delete_eol}, // Ignored flag: n
    {"delete-word", "s", NA, 0, 0, cmd_delete_word}, // Ignored flag: s
    {"eol", "", NA, 0, 0, cmd_eol},
    {"erase", "", NA, 0, 0, cmd_erase},
    {"erase-bol", "", NA, 0, 0, cmd_erase_bol},
    {"erase-word", "s", NA, 0, 0, cmd_erase_word}, // Ignored flag: s
    {"exec", "Me=i=no=pst", NFAA, 1, -1, cmd_exec},
    {"insert", "km", NA, 1, 1, cmd_insert}, // Ignored flag: k
    {"left", "", NA, 0, 0, cmd_left},
    {"paste", "acmn", NA, 0, 0, cmd_paste}, // Ignored flags: a, c
    {"right", "", NA, 0, 0, cmd_right},
    {"toggle", "gv", NA, 1, -1, cmd_toggle}, // Ignored flag: v
    {"word-bwd", "s", NA, 0, 0, cmd_word_bwd}, // Ignored flag: s
    {"word-fwd", "s", NA, 0, 0, cmd_word_fwd}, // Ignored flag: s
};

static const Command search_cmds[] = {
    {"accept", "Hcel", NA, 0, 0, cmd_search_mode_accept},
    {"direction", "", NA, 0, 0, cmd_direction},
    {"history-next", "S", NA, 0, 0, cmd_search_history_next},
    {"history-prev", "S", NA, 0, 0, cmd_search_history_prev},
};

static const Command command_cmds[] = {
    {"accept", "H", NA, 0, 0, cmd_command_mode_accept},
    {"complete-next", "", NA, 0, 0, cmd_complete_next},
    {"complete-prev", "", NA, 0, 0, cmd_complete_prev},
    {"history-next", "S", NA, 0, 0, cmd_command_history_next},
    {"history-prev", "S", NA, 0, 0, cmd_command_history_prev},
};

UNITTEST {
    CHECK_CMDS_ARRAY(common_cmds);
    CHECK_CMDS_ARRAY(search_cmds);
    CHECK_CMDS_ARRAY(command_cmds);
}

static const Command *find_cmd_mode_command(const char *name)
{
    const Command *cmd = BSEARCH(name, common_cmds, command_cmp);
    return cmd ? cmd : BSEARCH(name, command_cmds, command_cmp);
}

static const Command *find_search_mode_command(const char *name)
{
    const Command *cmd = BSEARCH(name, common_cmds, command_cmp);
    return cmd ? cmd : BSEARCH(name, search_cmds, command_cmp);
}

const CommandSet cmd_mode_commands = {
    .lookup = find_cmd_mode_command,
};

const CommandSet search_mode_commands = {
    .lookup = find_search_mode_command,
};
