#include <stdlib.h>
#include "test.h"
#include "buffer.h"
#include "editor.h"
#include "indent.h"
#include "regexp.h"

static void test_find_buffer_by_id(TestContext *ctx)
{
    Buffer buffers[] = {
        {.id = 4},
        {.id = 7},
        {.id = 9},
    };

    PointerArray array = ptr_array_new(0);
    ptr_array_append(&array, &buffers[0]);
    ptr_array_append(&array, &buffers[1]);
    ptr_array_append(&array, &buffers[2]);

    EXPECT_PTREQ(find_buffer_by_id(&array, 4), &buffers[0]);
    EXPECT_PTREQ(find_buffer_by_id(&array, 7), &buffers[1]);
    EXPECT_PTREQ(find_buffer_by_id(&array, 9), &buffers[2]);
    EXPECT_NULL(find_buffer_by_id(&array, 1));
    EXPECT_NULL(find_buffer_by_id(&array, 2));
    EXPECT_NULL(find_buffer_by_id(&array, 3));
    EXPECT_NULL(find_buffer_by_id(&array, 5));
    EXPECT_NULL(find_buffer_by_id(&array, 6));
    EXPECT_NULL(find_buffer_by_id(&array, 8));
    EXPECT_NULL(find_buffer_by_id(&array, 10));

    ptr_array_free_array(&array);
}

static void test_buffer_mark_lines_changed(TestContext *ctx)
{
    Buffer b = {
        .changed_line_min = 101,
        .changed_line_max = 399,
    };

    buffer_mark_lines_changed(&b, 400, 12);
    EXPECT_EQ(b.changed_line_min, 12);
    EXPECT_EQ(b.changed_line_max, 400);

    buffer_mark_lines_changed(&b, 3, 3);
    EXPECT_EQ(b.changed_line_min, 3);
    EXPECT_EQ(b.changed_line_max, 400);

    buffer_mark_lines_changed(&b, 3, 990);
    EXPECT_EQ(b.changed_line_min, 3);
    EXPECT_EQ(b.changed_line_max, 990);

    buffer_mark_lines_changed(&b, 1234, 1);
    EXPECT_EQ(b.changed_line_min, 1);
    EXPECT_EQ(b.changed_line_max, 1234);
}

static void test_make_indent(TestContext *ctx)
{
    LocalOptions options = {
        .expand_tab = false,
        .indent_width = 8,
        .tab_width = 8,
    };

    String indent = make_indent(&options, 16);
    EXPECT_STRING_EQ_CSTRING(&indent, "\t\t");
    string_free(&indent);

    indent = make_indent(&options, 17);
    EXPECT_STRING_EQ_CSTRING(&indent, "\t\t ");
    string_free(&indent);

    indent = make_indent(&options, 20);
    EXPECT_STRING_EQ_CSTRING(&indent, "\t\t    ");
    string_free(&indent);

    indent = make_indent(&options, 24);
    EXPECT_STRING_EQ_CSTRING(&indent, "\t\t\t");
    string_free(&indent);

    indent = make_indent(&options, 0);
    EXPECT_STRING_EQ_CSTRING(&indent, "");
    string_free(&indent);

    options.expand_tab = true;

    indent = make_indent(&options, 8);
    EXPECT_STRING_EQ_CSTRING(&indent, "        ");
    string_free(&indent);

    indent = make_indent(&options, 7);
    EXPECT_STRING_EQ_CSTRING(&indent, "       ");
    string_free(&indent);

    indent = make_indent(&options, 0);
    EXPECT_STRING_EQ_CSTRING(&indent, "");
    string_free(&indent);
}

static void test_get_indent_for_next_line(TestContext *ctx)
{
    static const char pattern[] = "\\{$";
    const InternedRegexp *ir = regexp_intern(NULL, pattern);
    ASSERT_NONNULL(ir);

    LocalOptions options = {
        .brace_indent = false,
        .expand_tab = true,
        .indent_regex = ir,
        .indent_width = 4,
        .tab_width = 8,
    };

    String indent = get_indent_for_next_line(&options, strview("foo {"));
    EXPECT_STRING_EQ_CSTRING(&indent, "    ");
    string_free(&indent);

    indent = get_indent_for_next_line(&options, strview("foo"));
    EXPECT_STRING_EQ_CSTRING(&indent, "");
    string_free(&indent);

    indent = get_indent_for_next_line(&options, strview(NULL));
    EXPECT_STRING_EQ_CSTRING(&indent, "");
    string_free(&indent);
}

static void test_buffer_insert_bytes(TestContext *ctx)
{
    char text[600];
    size_t len = sizeof(text); // > BLOCK_EDIT_SIZE
    memset(text, 'a', len);
    text[len - 1] = '\n';

    for (size_t i = 72; i < len; i += 72) {
        text[i] = '\n';
    }

    EditorState *e = ctx->userdata;
    View *view = window_open_empty_buffer(e->window);
    const Buffer *buffer = view->buffer;
    uintmax_t counts[2];
    buffer_count_blocks_and_bytes(buffer, counts);
    EXPECT_EQ(counts[0], 1);
    EXPECT_EQ(counts[1], 0);
    EXPECT_EQ(buffer->nl, 0);

    const StringView ins = string_view(text, len);
    buffer_insert_bytes(view, ins);
    buffer_count_blocks_and_bytes(buffer, counts);
    EXPECT_EQ(counts[0], 2);
    EXPECT_EQ(counts[1], ins.length);
    EXPECT_EQ(buffer->nl, 9);

    block_iter_goto_offset(&view->cursor, ins.length / 2);
    EXPECT_EQ(view->cursor.offset, 300);
    buffer_insert_bytes(view, ins);
    EXPECT_EQ(view->cursor.offset, 300);
    buffer_count_blocks_and_bytes(buffer, counts);
    EXPECT_EQ(counts[0], 4);
    EXPECT_EQ(counts[1], ins.length * 2);
    EXPECT_EQ(buffer->nl, 18);

    window_close_current_view(e->window);
}

static String buffer_get_contents(const Buffer *buffer)
{
    String contents = string_new(buffer_count_bytes(buffer));
    const Block *blk;
    block_for_each(blk, &buffer->blocks) {
        string_append_buf(&contents, blk->data, blk->size);
    }

    return contents;
}

static void test_split_and_insert(TestContext *ctx)
{
    enum {
        LINE_LEN = 11,
        NR_LINES = 40,
        BASE_LEN = LINE_LEN * NR_LINES,
        INS_LEN = 100,
    };

    char base[BASE_LEN];
    char ins[INS_LEN];
    char expected[BASE_LEN + INS_LEN];

    for (size_t i = 0; i < NR_LINES; i++) {
        for (size_t j = 0; j < LINE_LEN - 1; j++) {
            base[(i * LINE_LEN) + j] = 'a' + (char)(i % 26);
        }
        base[(i * LINE_LEN) + LINE_LEN - 1] = '\n';
    }

    memset(ins, 'X', sizeof ins);
    memcpy(expected, base, 5);
    memset(expected + 5, 'X', INS_LEN);
    memcpy(expected + 5 + INS_LEN, base + 5, BASE_LEN - 5);

    EditorState *e = ctx->userdata;
    View *view = window_open_empty_buffer(e->window);
    const Buffer *buffer = view->buffer;
    buffer_insert_bytes(view, string_view(base, sizeof base));

    uintmax_t counts[2];
    buffer_count_blocks_and_bytes(buffer, counts);
    EXPECT_EQ(counts[0], 1);
    EXPECT_EQ(counts[1], sizeof base);
    EXPECT_EQ(buffer->nl, NR_LINES);

    // Insert without a newline in the middle of a line, so the resulting
    // line spans the prefix/insert/suffix regions split_and_insert() copies
    block_iter_goto_offset(&view->cursor, 5);
    buffer_insert_bytes(view, string_view(ins, sizeof ins));

    buffer_count_blocks_and_bytes(buffer, counts);
    EXPECT_TRUE(counts[0] > 1);
    EXPECT_EQ(counts[1], sizeof expected);
    EXPECT_EQ(buffer->nl, NR_LINES);

    String contents = buffer_get_contents(buffer);
    EXPECT_MEMEQ(contents.buffer, contents.len, expected, sizeof expected);
    string_free(&contents);

    window_close_current_view(e->window);
}

static const TestEntry tests[] = {
    TEST(test_find_buffer_by_id),
    TEST(test_buffer_mark_lines_changed),
    TEST(test_make_indent),
    TEST(test_get_indent_for_next_line),
    TEST(test_buffer_insert_bytes),
    TEST(test_split_and_insert),
};

const TestGroup buffer_tests = TEST_GROUP(tests);
