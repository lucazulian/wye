// Tests of what finds things again in the agent's conversations: text in the rows a
// conversation is shown in (text/shown_find), the messages of every thread searched together
// (ai/thread_search), and the messages the person pinned (ai/agent, ai/thread_file).
#include "test.h"

#include "ai/thread_search.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/shown_find.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// --- text in rows --------------------------------------------------------------------------

static u32 find_in(const char *query, u32 flags, const ShownRow *rows, usize count, u32 max,
                   ShownSpans *spans) {
    Search *s = search_new(str_from_cstr(query), flags, NULL);
    u32 n = s ? shown_find(s, rows, count, max, spans) : 0;
    search_free(s);
    return n;
}

static void check_span(const ShownSpans *spans, usize i, u32 match, u32 row, u32 start, u32 end) {
    CHECK(i < spans->len);
    if (i >= spans->len) return;
    CHECK_EQ(spans->items[i].match, match);
    CHECK_EQ(spans->items[i].row, row);
    CHECK_EQ(spans->items[i].start, start);
    CHECK_EQ(spans->items[i].end, end);
}

TEST(shown_find_matches_on_their_rows) {
    ShownRow rows[] = {{S("one two"), 0, MDC_NEW_LINE},
                       {S(""), 0, MDC_NEW_LINE},
                       {S("Two and two"), 0, MDC_NEW_LINE}};
    ShownSpans spans = {0};
    CHECK_EQ(find_in("two", 0, rows, 3, 100, &spans), 3);
    CHECK_EQ(spans.len, 3);
    check_span(&spans, 0, 0, 0, 4, 7);
    check_span(&spans, 1, 1, 2, 0, 3);
    check_span(&spans, 2, 2, 2, 8, 11);
    // Matching case, and whole words, as the search they are given says.
    array_clear(&spans);
    CHECK_EQ(find_in("two", FIND_CASE, rows, 3, 100, &spans), 2);
    check_span(&spans, 1, 1, 2, 8, 11);
    array_clear(&spans);
    CHECK_EQ(find_in("tw", FIND_WORD, rows, 3, 100, &spans), 0);
    CHECK_EQ(spans.len, 0);
    array_free(&spans);
}

TEST(shown_find_a_match_goes_on_to_the_next_row) {
    // "see the long word" wrapped at a space, then "word" cut where the grid ends; the rows
    // that go on are indented by two blanks that are no part of the line.
    ShownRow rows[] = {{S("see the"), 0, MDC_NEW_LINE},
                       {S("  long wo"), 2, MDC_AFTER_SPACE},
                       {S("  rd"), 2, MDC_JOINED},
                       {S("the long"), 0, MDC_NEW_LINE}};
    ShownSpans spans = {0};
    // Over the space the rows are joined by: a part on each row, the indentation left out.
    CHECK_EQ(find_in("the long", 0, rows, 4, 100, &spans), 2);
    CHECK_EQ(spans.len, 3);
    check_span(&spans, 0, 0, 0, 4, 7);
    check_span(&spans, 1, 0, 1, 2, 6);
    check_span(&spans, 2, 1, 3, 0, 8);
    // Over a cut in the middle of a word.
    array_clear(&spans);
    CHECK_EQ(find_in("word", 0, rows, 4, 100, &spans), 1);
    CHECK_EQ(spans.len, 2);
    check_span(&spans, 0, 0, 1, 7, 9);
    check_span(&spans, 1, 0, 2, 2, 4);
    // Over three rows.
    array_clear(&spans);
    CHECK_EQ(find_in("the long word", 0, rows, 4, 100, &spans), 1);
    CHECK_EQ(spans.len, 3);
    check_span(&spans, 0, 0, 0, 4, 7);
    check_span(&spans, 1, 0, 1, 2, 9);
    check_span(&spans, 2, 0, 2, 2, 4);
    // Never over a line break: "long" then "the" are on two lines.
    array_clear(&spans);
    CHECK_EQ(find_in("word the", 0, rows, 4, 100, &spans), 0);
    CHECK_EQ(find_in("wordthe", 0, rows, 4, 100, &spans), 0);
    // The indentation of a row that goes on is not searched, that of a line's first row is.
    CHECK_EQ(find_in("  long", 0, rows, 4, 100, &spans), 0);
    ShownRow indented[] = {{S("  item"), 2, MDC_NEW_LINE}};
    CHECK_EQ(find_in("  item", 0, indented, 1, 100, &spans), 1);
    check_span(&spans, 0, 0, 0, 0, 6);
    array_free(&spans);
}

TEST(shown_find_edges) {
    ShownSpans spans = {0};
    // The space two rows are joined by is on neither: a match that is only that space is none.
    ShownRow joined[] = {{S("a"), 0, MDC_NEW_LINE}, {S("b c"), 0, MDC_AFTER_SPACE}};
    CHECK_EQ(find_in(" ", 0, joined, 2, 100, &spans), 1);
    CHECK_EQ(spans.len, 1);
    check_span(&spans, 0, 0, 1, 1, 2);
    // A match that ends with that space has its part on the first row only.
    array_clear(&spans);
    CHECK_EQ(find_in("a ", 0, joined, 2, 100, &spans), 1);
    CHECK_EQ(spans.len, 1);
    check_span(&spans, 0, 0, 0, 0, 1);
    // No more matches than asked for, also when a line has more.
    ShownRow many[] = {{S("aaa"), 0, MDC_NEW_LINE}, {S("aa"), 0, MDC_NEW_LINE}};
    array_clear(&spans);
    CHECK_EQ(find_in("a", 0, many, 2, 4, &spans), 4);
    CHECK_EQ(spans.len, 4);
    check_span(&spans, 3, 3, 1, 0, 1);
    array_clear(&spans);
    CHECK_EQ(find_in("a", 0, many, 2, 2, &spans), 2);
    CHECK_EQ(spans.len, 2);
    array_clear(&spans);
    CHECK_EQ(find_in("a", 0, many, 2, 0, &spans), 0);
    CHECK_EQ(find_in("a", 0, many, 0, 9, &spans), 0);
    // A first row that says it goes on has nothing before it to go on from.
    ShownRow first[] = {{S("  ab"), 2, MDC_AFTER_SPACE}, {S("  cd"), 2, MDC_JOINED}};
    CHECK_EQ(find_in(" abcd", 0, first, 2, 9, &spans), 1);
    check_span(&spans, 0, 0, 0, 1, 4);
    check_span(&spans, 1, 0, 1, 2, 4);
    CHECK_EQ(find_in("^  ab", FIND_REGEX, first, 2, 9, &spans), 1);
    // An indentation said to be longer than the row leaves nothing of it.
    ShownRow short_row[] = {
        {S("ab"), 0, MDC_NEW_LINE}, {S(" "), 5, MDC_JOINED}, {S("c"), 0, MDC_JOINED}};
    array_clear(&spans);
    CHECK_EQ(find_in("abc", 0, short_row, 3, 9, &spans), 1);
    CHECK_EQ(spans.len, 2);
    check_span(&spans, 1, 0, 2, 0, 1);
    // A regular expression is anchored to the line, not to the row.
    array_clear(&spans);
    ShownRow wrapped[] = {{S("end of"), 0, MDC_NEW_LINE}, {S("line"), 0, MDC_AFTER_SPACE}};
    CHECK_EQ(find_in("of$", FIND_REGEX, wrapped, 2, 9, &spans), 0);
    CHECK_EQ(find_in("^line", FIND_REGEX, wrapped, 2, 9, &spans), 0);
    CHECK_EQ(find_in("line$", FIND_REGEX, wrapped, 2, 9, &spans), 1);
    check_span(&spans, 0, 0, 1, 0, 4);
    // Nothing is read past the last row: these are in memory of exactly their size.
    ShownRow *exact = malloc(2 * sizeof *exact);
    exact[0] = (ShownRow){S("one"), 0, MDC_NEW_LINE};
    exact[1] = (ShownRow){S("two"), 0, MDC_NEW_LINE};
    array_clear(&spans);
    CHECK_EQ(find_in("o", 0, exact, 2, 9, &spans), 2);
    free(exact);
    array_free(&spans);
}

// --- pins ----------------------------------------------------------------------------------

TEST(transcript_pin_marks_messages_only) {
    Transcript t = {0};
    transcript_add(&t, NOTE_USER, S("question"));
    transcript_add(&t, NOTE_TOOL, S("read_file a.c"));
    transcript_add(&t, NOTE_ASSISTANT, S("answer"));
    transcript_add(&t, NOTE_THOUGHT, S("hm"));
    transcript_add(&t, NOTE_ERROR, S("no"));
    transcript_add(&t, NOTE_INFO, S("note"));
    static const bool message[] = {true, false, true, false, false, false};
    for (usize i = 0; i < t.notes.len; i++) {
        CHECK_EQ(note_is_message(&t.notes.items[i]), message[i]);
        CHECK(!t.notes.items[i].pinned);
        u64 before = t.revision;
        CHECK_EQ(transcript_pin(&t, i, true), message[i]);
        CHECK_EQ(t.notes.items[i].pinned, message[i]);
        // A change is one the thread's file is written for; no change is none.
        CHECK_EQ(t.revision, before + (message[i] ? 1 : 0));
    }
    u64 before = t.revision;
    CHECK(transcript_pin(&t, 0, true)); // pinned already
    CHECK_EQ(t.revision, before);
    CHECK(transcript_pin(&t, 0, false));
    CHECK(!t.notes.items[0].pinned);
    CHECK(t.notes.items[2].pinned);
    CHECK_EQ(t.revision, before + 1);
    CHECK(!transcript_pin(&t, t.notes.len, true)); // past the end
    CHECK_EQ(t.revision, before + 1);
    transcript_clear(&t);
}

TEST(threads_pins_kept_in_the_file) {
    ThreadRecord r = {0};
    thread_new_id(r.id, sizeof r.id);
    transcript_add(&r.transcript, NOTE_USER, S("question"));
    transcript_add(&r.transcript, NOTE_ASSISTANT, S("answer"));
    transcript_add(&r.transcript, NOTE_ASSISTANT, S("more"));
    CHECK(transcript_pin(&r.transcript, 1, true));
    ByteBuf json = {0};
    thread_encode(&r, &json);
    Str text = {(const char *)json.items, json.len};
    // Said only of the notes that are pinned.
    usize first = str_find(text, S("\"pinned\":true"));
    CHECK(first != STR_NPOS);
    CHECK(first == STR_NPOS ||
          str_find(str_sub(text, first + 1, text.len), S("\"pinned\"")) == STR_NPOS);
    ArenaMark scratch = scratch_begin(NULL);
    ThreadRecord back;
    Str why = {0};
    CHECK(thread_decode(text, &back, scratch.arena, &why));
    CHECK_EQ(back.transcript.notes.len, 3);
    if (back.transcript.notes.len == 3) {
        CHECK(!back.transcript.notes.items[0].pinned);
        CHECK(back.transcript.notes.items[1].pinned);
        CHECK(!back.transcript.notes.items[2].pinned);
    }
    thread_record_free(&back);
    // A file that pins what is no message, or says it with something that is not true: no pin.
    Str odd = S("{\"version\":1,\"id\":\"0000000001-00000001\",\"notes\":["
                "{\"kind\":\"tool\",\"text\":\"ls\",\"pinned\":true},"
                "{\"kind\":\"user\",\"text\":\"a\",\"pinned\":\"yes\"},"
                "{\"kind\":\"user\",\"text\":\"b\",\"pinned\":false},"
                "{\"kind\":\"assistant\",\"text\":\"c\",\"pinned\":true}]}");
    CHECK(thread_decode(odd, &back, scratch.arena, &why));
    CHECK_EQ(back.transcript.notes.len, 4);
    if (back.transcript.notes.len == 4) {
        CHECK(!back.transcript.notes.items[0].pinned);
        CHECK(!back.transcript.notes.items[1].pinned);
        CHECK(!back.transcript.notes.items[2].pinned);
        CHECK(back.transcript.notes.items[3].pinned);
    }
    thread_record_free(&back);
    scratch_end(scratch);
    array_free(&json);
    transcript_clear(&r.transcript);
}

// --- every thread searched -----------------------------------------------------------------

static void say(Transcript *t, NoteKind kind, const char *text, i64 at) {
    transcript_add(t, kind, str_from_cstr(text))->at = at;
}

TEST(thread_search_finds_messages_in_every_thread) {
    Transcript one = {0}, two = {0};
    say(&one, NOTE_USER, "Where is the Parser?", 1000);
    say(&one, NOTE_TOOL, "search parser", 1500);
    say(&one, NOTE_ASSISTANT, "In src/parse.c.\n\n  The parser reads tokens.  \nDone.", 2000);
    say(&one, NOTE_THOUGHT, "the parser again", 2500);
    say(&one, NOTE_ERROR, "parser error", 2600);
    say(&one, NOTE_INFO, "parser info", 2700);
    say(&two, NOTE_USER, "unrelated", 3000);
    say(&two, NOTE_ASSISTANT, "PARSER\tand lexer", 4000);
    ThreadIndex *x = thread_index_new();
    CHECK_EQ(thread_index_threads(x), 0);
    thread_index_add(x, "id-one", "First", &one);
    thread_index_add(x, "id-two", "Second", &two);
    thread_index_add(x, "id-one", "Again", &two); // there already: not added again
    CHECK_EQ(thread_index_threads(x), 2);
    // The index keeps its own copy of what was said.
    transcript_clear(&one);
    transcript_clear(&two);

    ArenaMark scratch = scratch_begin(NULL);
    ThreadFound *found;
    // Whatever the case; only what was said, not calls, thoughts, errors or notes; the threads
    // in the order they were added, the last message of each first.
    CHECK_EQ(thread_index_search(x, S("parser"), 10, scratch.arena, &found), 3);
    CHECK_STR(str_from_cstr(found[0].id), S("id-one"));
    CHECK_STR(str_from_cstr(found[0].title), S("First"));
    CHECK_EQ(found[0].note, 2);
    CHECK_EQ(found[0].kind, NOTE_ASSISTANT);
    CHECK_EQ(found[0].at, 2000);
    // The line of the match, without the blanks around it.
    CHECK_STR(found[0].line, S("The parser reads tokens."));
    CHECK_EQ(found[1].note, 0);
    CHECK_EQ(found[1].kind, NOTE_USER);
    CHECK_EQ(found[1].at, 1000);
    CHECK_STR(found[1].line, S("Where is the Parser?"));
    CHECK_STR(str_from_cstr(found[2].id), S("id-two"));
    CHECK_STR(str_from_cstr(found[2].title), S("Second"));
    CHECK_EQ(found[2].note, 1);
    CHECK_STR(found[2].line, S("PARSER and lexer")); // the tab as a blank
    // One result for a message, however many times it says it; the blanks around what is
    // asked are not part of it.
    CHECK_EQ(thread_index_search(x, S("  e  "), 10, scratch.arena, &found), 4);
    // No more than asked for.
    CHECK_EQ(thread_index_search(x, S("parser"), 2, scratch.arena, &found), 2);
    CHECK_EQ(found[1].note, 0);
    CHECK_EQ(thread_index_search(x, S("parser"), 0, scratch.arena, &found), 0);
    // Nothing for nothing.
    CHECK_EQ(thread_index_search(x, S(""), 10, scratch.arena, &found), 0);
    CHECK_EQ(thread_index_search(x, S("  \t "), 10, scratch.arena, &found), 0);
    CHECK_EQ(thread_index_search(x, S("nowhere"), 10, scratch.arena, &found), 0);
    // What is asked is text, not a pattern.
    CHECK_EQ(thread_index_search(x, S("pars.r"), 10, scratch.arena, &found), 0);
    CHECK_EQ(thread_index_search(x, S("parse.c"), 10, scratch.arena, &found), 1);
    scratch_end(scratch);
    thread_index_free(x);
    thread_index_free(NULL);
}

TEST(thread_search_cuts_a_long_line_around_the_match) {
    ArenaMark scratch = scratch_begin(NULL);
    // 60 two-byte letters, the match, 200 more: cut on both sides, never inside a letter.
    Str text = S("");
    for (int i = 0; i < 60; i++) text = str_concat(scratch.arena, text, S("\xC3\xA9"));
    text = str_concat(scratch.arena, text, S("needle"));
    for (int i = 0; i < 200; i++) text = str_concat(scratch.arena, text, S("\xC3\xA8"));
    Transcript t = {0};
    transcript_add(&t, NOTE_ASSISTANT, text);
    transcript_add(&t, NOTE_ASSISTANT, S("short needle"));
    transcript_add(&t, NOTE_ASSISTANT,
                   S("0123456789012345678901234567890123456789needle at forty"));
    transcript_add(&t, NOTE_ASSISTANT,
                   S("x0123456789012345678901234567890123456789needle past forty"));
    ThreadIndex *x = thread_index_new();
    thread_index_add(x, "id", "T", &t);
    ThreadFound *found;
    CHECK_EQ(thread_index_search(x, S("needle"), 10, scratch.arena, &found), 4);
    // Forty bytes before the match are kept: a line that has no more is whole.
    CHECK_STR(found[0].line, S("\xe2\x80\xa6"
                               "0123456789012345678901234567890123456789needle past forty"));
    CHECK_STR(found[1].line, S("0123456789012345678901234567890123456789needle at forty"));
    CHECK_STR(found[2].line, S("short needle"));
    Str line = found[3].line;
    CHECK(str_starts_with(line, S("\xe2\x80\xa6\xC3\xA9")));
    CHECK(str_ends_with(line, S("\xC3\xA8\xe2\x80\xa6")));
    CHECK(str_find(line, S("needle")) == 3 + 40);
    CHECK_EQ(line.len, 3 + THREAD_FOUND_LINE + 3);
    bool valid = true;
    for (usize i = 0; i < line.len && valid;) {
        u32 cp;
        i += MAX(utf8_decode((const u8 *)line.ptr + i, line.len - i, &cp, &valid), 1);
    }
    CHECK(valid);
    thread_index_free(x);
    transcript_clear(&t);
    scratch_end(scratch);
}

// The line a message is found on, for one thread that says only `text`.
static Str line_found(Arena *arena, Str text) {
    Transcript t = {0};
    transcript_add(&t, NOTE_ASSISTANT, text);
    ThreadIndex *x = thread_index_new();
    thread_index_add(x, "id", "T", &t);
    ThreadFound *found;
    u32 n = thread_index_search(x, S("needle"), 1, arena, &found);
    Str line = n == 1 ? found[0].line : S("(not found)");
    thread_index_free(x);
    transcript_clear(&t);
    return line;
}

static Str times(Arena *arena, const char *piece, int n) {
    Str text = S("");
    for (int i = 0; i < n; i++) text = str_concat(arena, text, str_from_cstr(piece));
    return text;
}

TEST(thread_search_line_limits) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // A tab after the line's last word is a blank around it, as a space is.
    CHECK_STR(line_found(a, S("a needle here\t \t\nnext")), S("a needle here"));
    // Where the line begins in the message says nothing of how long it is.
    Str second = str_concat(a, times(a, "x", 200), S("\nshort needle"));
    CHECK_STR(line_found(a, second), S("short needle"));
    // As many bytes as a result shows are shown whole; one more is cut.
    Str fits = str_concat(a, S("needle"), times(a, "x", THREAD_FOUND_LINE - 6));
    CHECK_STR(line_found(a, fits), fits);
    CHECK_STR(line_found(a, str_concat(a, fits, S("x"))), str_concat(a, fits, S("\xe2\x80\xa6")));
    // A cut that falls inside a letter leaves the letter out, on either side: letters of
    // three bytes, 63 bytes before the match and the 160th byte in the middle of one.
    Str before = str_concat(a, times(a, "\xe2\x82\xac", 21), S("needle"));
    Str want = str_concat(a, S("\xe2\x80\xa6"), times(a, "\xe2\x82\xac", 13));
    CHECK_STR(line_found(a, before), str_concat(a, want, S("needle")));
    Str after = str_concat(a, S("needle"), times(a, "\xe2\x82\xac", 100));
    want = str_concat(a, S("needle"), times(a, "\xe2\x82\xac", 51));
    CHECK_STR(line_found(a, after), str_concat(a, want, S("\xe2\x80\xa6")));
    scratch_end(scratch);
}

// However many threads there are, the search reads those and no more.
TEST(thread_search_any_number_of_threads) {
    ArenaMark scratch = scratch_begin(NULL);
    Transcript t = {0};
    transcript_add(&t, NOTE_USER, S("a needle"));
    ThreadIndex *x = thread_index_new();
    for (u32 i = 1; i <= 33; i++) {
        thread_index_add(x, str_cstr(scratch.arena, str_fmt(scratch.arena, "id-%u", i)), "T", &t);
        ThreadFound *found;
        CHECK_EQ(thread_index_search(x, S("needle"), 100, scratch.arena, &found), i);
    }
    thread_index_free(x);
    transcript_clear(&t);
    scratch_end(scratch);
}

static char *search_temp_dir(Arena *arena) {
    const char *tmp = getenv("TMPDIR");
    char *path =
        str_cstr(arena, str_fmt(arena, "%s/wye-search-XXXXXX", tmp && *tmp ? tmp : "/tmp"));
    return test_temp_dir(path);
}

static void keep_thread(const char *dir, const char *id, const char *name, i64 updated,
                        const char *said) {
    ThreadRecord r = {0};
    snprintf(r.id, sizeof r.id, "%s", id);
    snprintf(r.name, sizeof r.name, "%s", name);
    r.updated = updated;
    transcript_add(&r.transcript, NOTE_USER, str_from_cstr(said));
    CHECK(thread_save(dir, &r));
    transcript_clear(&r.transcript);
}

// The threads of a folder come the last updated first, whatever order the folder lists them
// in, and those updated at the same time by their ids.
TEST(thread_search_orders_the_threads_of_a_folder) {
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = search_temp_dir(scratch.arena);
    CHECK(dir != NULL);
    if (!dir) {
        scratch_end(scratch);
        return;
    }
    static const struct {
        const char *id;
        i64 updated;
    } kept[] = {{"0000000001-00000001", 500}, {"0000000002-00000002", 100},
                {"0000000003-00000003", 900}, {"0000000004-00000004", 300},
                {"0000000005-00000005", 300}, {"0000000006-00000006", 700},
                {"0000000007-00000007", 200}, {"0000000008-00000008", 800}};
    static const int order[] = {3, 8, 6, 1, 4, 5, 7, 2};
    for (usize i = 0; i < ARRAY_LEN(kept); i++)
        keep_thread(dir, kept[i].id, "T", kept[i].updated, "the word");
    ThreadIndex *x = thread_index_new();
    CHECK_EQ(thread_index_add_dir(x, dir), ARRAY_LEN(kept));
    ThreadFound *found;
    CHECK_EQ(thread_index_search(x, S("word"), 10, scratch.arena, &found), ARRAY_LEN(kept));
    for (usize i = 0; i < ARRAY_LEN(order); i++)
        CHECK_STR(str_from_cstr(found[i].id), str_from_cstr(kept[order[i] - 1].id));
    thread_index_free(x);
    int status = system(str_cstr(scratch.arena, str_fmt(scratch.arena, "rm -rf '%s'", dir)));
    (void)status;
    scratch_end(scratch);
}

TEST(thread_search_reads_the_threads_kept_in_a_folder) {
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = search_temp_dir(scratch.arena);
    CHECK(dir != NULL);
    if (!dir) {
        scratch_end(scratch);
        return;
    }
    keep_thread(dir, "0000000001-00000001", "Old", 100, "the word is here");
    keep_thread(dir, "0000000002-00000002", "", 300, "First lines\nthe word again");
    keep_thread(dir, "0000000003-00000003", "Open", 200, "the word on disk");
    // What is no thread is left out: a file that does not decode, one that is not named as one.
    CHECK(os_write_file(
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/0000000004-00000004.json", dir)),
        S("{\"word\":")));
    CHECK(os_write_file(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/notes.txt", dir)),
                        S("word")));
    CHECK(os_write_file(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/Not An Id.json", dir)),
                        S("word")));

    ThreadIndex *x = thread_index_new();
    // An open thread is searched as it is now, not as its file has it.
    Transcript open = {0};
    transcript_add(&open, NOTE_USER, S("the word as it is now"));
    thread_index_add(x, "0000000003-00000003", "Open", &open);
    transcript_clear(&open);
    CHECK_EQ(thread_index_add_dir(x, dir), 2);
    CHECK_EQ(thread_index_threads(x), 3);
    CHECK_EQ(thread_index_add_dir(x, dir), 0); // all there already
    CHECK_EQ(thread_index_threads(x), 3);
    ThreadFound *found;
    CHECK_EQ(thread_index_search(x, S("word"), 10, scratch.arena, &found), 3);
    CHECK_STR(found[0].line, S("the word as it is now"));
    // Then the ones of the folder, the last updated first, under the titles they show.
    CHECK_STR(str_from_cstr(found[1].id), S("0000000002-00000002"));
    CHECK_STR(str_from_cstr(found[1].title), S("First lines"));
    CHECK_STR(found[1].line, S("the word again"));
    CHECK_STR(str_from_cstr(found[2].id), S("0000000001-00000001"));
    CHECK_STR(str_from_cstr(found[2].title), S("Old"));
    thread_index_free(x);

    // A folder that is not there holds nothing.
    x = thread_index_new();
    CHECK_EQ(
        thread_index_add_dir(x, str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/none", dir))),
        0);
    CHECK_EQ(thread_index_threads(x), 0);
    thread_index_free(x);
    int status = system(str_cstr(scratch.arena, str_fmt(scratch.arena, "rm -rf '%s'", dir)));
    (void)status;
    scratch_end(scratch);
}
