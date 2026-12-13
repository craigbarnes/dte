#include "test.h"
#include "ctags.h"
#include "editor.h"
#include "search.h"
#include "util/readfile.h"

static void test_parse_ctags_line(TestContext *ctx)
{
    StringView line = strview("foo\tfile.c\t/^int foo(char *s)$/;\"\tf\tfile:");
    Tag tag = {.pattern = NULL};
    EXPECT_TRUE(parse_ctags_line(&tag, line));
    EXPECT_EQ(tag.name.length, 3);
    EXPECT_PTREQ(tag.name.data, line.data);
    EXPECT_EQ(tag.filename.length, 6);
    EXPECT_PTREQ(tag.filename.data, line.data + 4);
    EXPECT_STREQ(tag.pattern, "^int foo(char \\*s)$");
    EXPECT_EQ(tag.lineno, 0);
    EXPECT_EQ(tag.kind, 'f');
    EXPECT_EQ(tag.local, true);
    free_tag(&tag);

    line = strview("abc\t123.py\t/^backslashes \\\\ in \\ \\: pattern$/");
    tag = (Tag){.pattern = NULL};
    EXPECT_TRUE(parse_ctags_line(&tag, line));
    EXPECT_EQ(tag.filename.length, 6);
    EXPECT_STREQ(tag.pattern, "^backslashes \\\\ in  : pattern$");
    EXPECT_EQ(tag.lineno, 0);
    EXPECT_EQ(tag.kind, 0);
    free_tag(&tag);

    line = strview("example\tsrc/xyz.c\t488;\"\tk");
    tag = (Tag){.pattern = NULL};
    EXPECT_TRUE(parse_ctags_line(&tag, line));
    EXPECT_EQ(tag.filename.length, 9);
    EXPECT_NULL(tag.pattern);
    EXPECT_EQ(tag.lineno, 488);
    EXPECT_EQ(tag.kind, 'k');
    free_tag(&tag);

    line = strview("x\tstr.c\t12495\tz");
    tag = (Tag){.pattern = NULL};
    EXPECT_TRUE(parse_ctags_line(&tag, line));
    EXPECT_NULL(tag.pattern);
    EXPECT_EQ(tag.lineno, 12495);
    EXPECT_EQ(tag.kind, 'z');
    free_tag(&tag);

    line = strview("name\tfile.c\t/^char after pattern with no tab delimiter/t");
    tag = (Tag){.pattern = NULL};
    EXPECT_FALSE(parse_ctags_line(&tag, line));
    free_tag(&tag);

    line = strview("bar\tsource.c\t/^unterminated pattern\tf");
    EXPECT_FALSE(parse_ctags_line(&tag, line));
    free_tag(&tag);

    line = (StringView)STRING_VIEW("tag-name\tfile.txt\t/^embedded NUL \0 char/\tf");
    EXPECT_FALSE(parse_ctags_line(&tag, line));
    free_tag(&tag);
}

static void test_next_tag(TestContext *ctx)
{
    static const struct {
        const char *name;
        char kind;
        bool local;
    } expected[] = {
        {"MIN_SIZE", 'e', true},
        {"TOMBSTONE", 'e', true},
        {"hashmap_clear", 'f', false},
        {"hashmap_do_init", 'f', true},
        {"hashmap_do_insert", 'f', true},
        {"hashmap_find", 'f', false},
        {"hashmap_free", 'f', false},
        {"hashmap_init", 'f', false},
        {"hashmap_insert", 'f', false},
        {"hashmap_insert_or_replace", 'f', false},
        {"hashmap_remove", 'f', false},
        {"hashmap_resize", 'f', true},
    };

    char buf[4096];
    ssize_t len = buf_read_file("test/data/ctags.txt", buf, sizeof(buf));
    ASSERT_TRUE(len >= 64);
    StringView src = string_view(buf, len);
    StringView prefix = strview("");
    Tag t;

    for (size_t i = 0, pos = 0; next_tag(src, &pos, prefix, false, &t); i++) {
        EXPECT_STRVIEW_EQ_CSTRING(t.name, expected[i].name);
        IEXPECT_EQ(t.kind, expected[i].kind);
        IEXPECT_EQ(t.local, expected[i].local);
        EXPECT_STRVIEW_EQ_CSTRING(t.filename, "src/util/hashmap.c");
        IEXPECT_EQ(t.lineno, 0);
        free_tag(&t);
    }

    size_t pos = 0;
    t.name = strview(NULL);
    prefix = strview("hashmap_res");
    EXPECT_TRUE(next_tag(src, &pos, prefix, false, &t));
    EXPECT_STRVIEW_EQ_CSTRING(t.name, "hashmap_resize");
    free_tag(&t);
    EXPECT_FALSE(next_tag(src, &pos, prefix, false, &t));
    pos = 0;
    EXPECT_FALSE(next_tag(src, &pos, prefix, true, &t));

    // ASan regression test for commit ca68bc98390c9e6258
    static const char malformed[3] = "foo"; // Deliberately NOT null-terminated
    src = string_view(malformed, sizeof(malformed));
    pos = 0;
    EXPECT_FALSE(next_tag(src, &pos, strview("foo"), true, &t));
}

// This is guaranteed to be an invalid expression in any POSIX-conforming
// regcomp(3) implementation (see: POSIX 2024 §9.3.6, item 3).
// https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/V1_chap09.html#tag_09_03_06
#define INVALID_REGEX_PATTERN "\\1"

static void test_search_tag(TestContext *ctx)
{
    EditorState *e = ctx->userdata;

    // ASan regression test for commit d3b0918a1e845dfd
    ErrorBuffer eb = {.print_to_stderr = false};
    EXPECT_FALSE(search_tag(e->view, &eb, INVALID_REGEX_PATTERN));
    EXPECT_TRUE(eb.is_error);
    EXPECT_EQ(eb.nr_errors, 1);
}

static const TestEntry tests[] = {
    TEST(test_parse_ctags_line),
    TEST(test_next_tag),
};

static const TestEntry tests_late[] = {
    TEST(test_search_tag),
};

const TestGroup ctags_tests = TEST_GROUP(tests);
const TestGroup ctags_tests_late = TEST_GROUP(tests_late);
