// The plan an agent writes in plan mode, as the person reviews it (ai/agent_plan): its steps,
// comments on them, what is sent for a verdict, the card the panel shows, and the thread's file.
#include "test.h"

#include "ai/agent_plan.h"
#include "base/utf8.h"

#include <stdlib.h>
#include <string.h>

static const char k_plan[] = "Two changes, then the tests.\n"
                             "\n"
                             "1. Rename `parse` in src/a.c\n"
                             "   and its callers.\n"
                             "2. Add a test\n"
                             "```\n"
                             "3. not a step, inside code\n"
                             "```\n"
                             "## Checking\n"
                             "Run `make test`.\n";

// The steps of a text in a buffer of exactly its length, so that ASan sees a byte read past it.
static u32 steps_exactly(Str text, AgentPlanStep *steps) {
    char *copy = malloc(text.len);
    memcpy(copy, text.ptr, text.len);
    u32 n = agent_plan_steps((Str){copy, text.len}, steps, 8);
    free(copy);
    return n;
}

TEST(agent_plan_steps_are_numbered_items_and_headings_outside_code) {
    Str text = S(k_plan);
    AgentPlanStep steps[8];
    u32 n = agent_plan_steps(text, steps, 8);
    CHECK_EQ(n, 3);
    CHECK_STR(agent_plan_step_title(text, steps[0]), S("Rename `parse` in src/a.c"));
    CHECK_STR(agent_plan_step_title(text, steps[1]), S("Add a test"));
    CHECK_STR(agent_plan_step_title(text, steps[2]), S("Checking"));
    CHECK_EQ(steps[0].indent, 3);
    CHECK_EQ(steps[2].indent, 0);
    // A step runs to the next one; the last to the end.
    CHECK_STR(str_sub(text, steps[0].start, steps[0].end),
              S("1. Rename `parse` in src/a.c\n   and its callers.\n"));
    CHECK_EQ(steps[2].end, text.len);
    // Not steps: an item that is indented, a number without a space, a heading without one.
    CHECK_EQ(agent_plan_steps(S("  1. indented\n1.5 kg\n#tag\n"), steps, 8), 0);
    CHECK_EQ(agent_plan_steps(S("12) twelve\n###### six\n"), steps, 8), 2);
    CHECK_EQ(steps[0].indent, 4);
    // The edges of a marker: six # at most, nine digits at most, a tab after the number.
    CHECK_EQ(steps_exactly(S("####### seven"), steps), 0);
    CHECK_EQ(steps_exactly(S("##"), steps), 1);
    CHECK_EQ(steps_exactly(S("123456789. nine"), steps), 1);
    CHECK_EQ(steps[0].indent, 11);
    CHECK_EQ(steps_exactly(S("1234567890. ten"), steps), 0);
    CHECK_EQ(steps_exactly(S("1.\ttab"), steps), 1);
    CHECK_EQ(steps[0].indent, 3);
    // Not steps: a blank line, text before the number, no number, no dot, a number alone.
    CHECK_EQ(steps_exactly(S("\n \n#1. hash\nx1. letter\n. dot\n1x y"), steps), 0);
    CHECK_EQ(steps_exactly(S("1."), steps), 0);
    CHECK_EQ(steps_exactly(S("12"), steps), 0);
    // No more than cap: the rest belong to the last one.
    CHECK_EQ(agent_plan_steps(S("1. a\n2. b\n3. c\n"), steps, 2), 2);
    CHECK_EQ(steps[1].end, 15);
}

TEST(agent_plan_versions_and_comments) {
    AgentPlan p = {0};
    const char *why = NULL;
    CHECK(!agent_plan_comment(&p, 0, S("early"), &why));
    CHECK(!agent_plan_write(&p, S("  \n"), S("c1"), &why));
    CHECK(!agent_plan_write(&p, S("bad \xff"), S("c1"), &why));
    CHECK(agent_plan_write(&p, S(k_plan), S("call-1"), &why));
    CHECK_EQ(p.version, 1);
    CHECK_STR(str_from_cstr(p.call), S("call-1"));
    CHECK(agent_plan_comment(&p, 1, S("  Test the error too.  "), &why));
    CHECK(agent_plan_comment(&p, AGENT_PLAN_WHOLE, S("Keep it small."), &why));
    CHECK(!agent_plan_comment(&p, 3, S("no such step"), &why));
    CHECK(!agent_plan_comment(&p, 0, S("   "), &why));
    CHECK_EQ(p.comments.len, 2);
    CHECK_STR(str_from_cstr(p.comments.items[0].text), S("Test the error too."));
    CHECK_EQ(agent_plan_comment_step(&p, 0), 1);
    CHECK_EQ(agent_plan_comment_step(&p, 1), AGENT_PLAN_WHOLE);
    // A new version keeps the comments not sent, with the step that begins the same way.
    CHECK(agent_plan_write(&p, S("1. Add a test\n2. Rename it\n"), S("call-2"), &why));
    CHECK_EQ(p.version, 2);
    CHECK_EQ(agent_plan_comment_step(&p, 0), 0);
    CHECK(agent_plan_write(&p, S("1. Something else\n"), S("call-3"), &why));
    CHECK_EQ(agent_plan_comment_step(&p, 0), -1);
    CHECK(agent_plan_uncomment(&p, 0));
    CHECK(!agent_plan_uncomment(&p, 5));
    CHECK_EQ(p.comments.len, 1);
    agent_plan_free(&p);
}

TEST(agent_plan_feedback_says_the_verdict_and_every_comment) {
    Arena *arena = arena_new(0);
    AgentPlan p = {0};
    const char *why;
    agent_plan_write(&p, S(k_plan), S("c"), &why);
    CHECK_STR(agent_plan_feedback(&p, arena, PLAN_VERDICT_PROCEED),
              S("I approve your plan (version 1). Carry it out now."));
    agent_plan_comment(&p, 0, S("Keep the old name\nas an alias."), &why);
    agent_plan_comment(&p, AGENT_PLAN_WHOLE, S("Fine otherwise."), &why);
    Str revise = agent_plan_feedback(&p, arena, PLAN_VERDICT_REVISE);
    CHECK(str_starts_with(revise, S("Do not carry out your plan (version 1) yet.")));
    CHECK(str_find(revise, S("On step 1, \"Rename `parse` in src/a.c\":\n> Keep the old name\n> "
                             "as an alias.\n")) != STR_NPOS);
    CHECK(str_find(revise, S("On the whole plan:\n> Fine otherwise.\n")) != STR_NPOS);
    CHECK(str_find(agent_plan_feedback(&p, arena, PLAN_VERDICT_DELEGATE), S("delegate tool")) !=
          STR_NPOS);
    agent_plan_sent(&p, PLAN_VERDICT_REVISE);
    CHECK_EQ(p.comments.len, 0);
    CHECK_EQ(p.approved, 0);
    agent_plan_sent(&p, PLAN_VERDICT_PROCEED);
    CHECK_EQ(p.approved, 1);
    // A comment on a step of an earlier version says which.
    agent_plan_comment(&p, 1, S("and the edge case"), &why);
    agent_plan_write(&p, S("1. Only this\n"), S("d"), &why);
    CHECK_EQ(p.approved, 0);
    CHECK(str_find(agent_plan_feedback(&p, arena, PLAN_VERDICT_REVISE),
                   S("On a step of an earlier version, \"Add a test\":\n> and the edge case\n")) !=
          STR_NPOS);
    agent_plan_free(&p);
    arena_free(arena);
}

TEST(agent_plan_card_has_links_while_open) {
    Arena *arena = arena_new(0);
    AgentPlan p = {0};
    const char *why;
    CHECK_STR(agent_plan_card(&p, arena, true, true), S(""));
    agent_plan_write(&p, S(k_plan), S("c"), &why);
    agent_plan_comment(&p, 0, S("Alias it."), &why);
    Str card = agent_plan_card(&p, arena, true, false);
    CHECK(str_starts_with(card, S("**Plan, version 1** \xc2\xb7 [Open as a document]"
                                  "(wye-plan:open)\n\nTwo changes, then the tests.\n")));
    // Under step 1, inside its list item: the comment, its Remove, then Comment.
    CHECK(str_find(card, S("   and its callers.\n\n   > Alias it.\n   > [Remove](wye-plan:remove:1)"
                           "\n\n   [Comment](wye-plan:comment:1)\n")) != STR_NPOS);
    CHECK(str_find(card, S("[Comment](wye-plan:comment:3)")) != STR_NPOS);
    CHECK(str_find(card, S("[Comment on the plan](wye-plan:comment:all) \xc2\xb7 [Revise]"
                           "(wye-plan:revise) \xc2\xb7 [Proceed](wye-plan:proceed)\n")) !=
          STR_NPOS);
    CHECK(str_find(card, S("wye-plan:delegate")) == STR_NPOS);
    // No section for comments on the whole plan, or on an earlier version, without one.
    CHECK(str_find(card, S("**On the whole plan**")) == STR_NPOS);
    CHECK(str_find(card, S("**On an earlier version**")) == STR_NPOS);
    CHECK(str_find(agent_plan_card(&p, arena, true, true), S("[Proceed in threads]")) != STR_NPOS);
    // Closed: no link but Open; an approved plan says so.
    agent_plan_sent(&p, PLAN_VERDICT_PROCEED);
    card = agent_plan_card(&p, arena, false, true);
    CHECK(str_starts_with(card, S("**Plan, version 1**, approved")));
    CHECK(str_find(card, S("wye-plan:comment")) == STR_NPOS);
    CHECK(str_find(card, S("wye-plan:proceed")) == STR_NPOS);
    agent_plan_free(&p);
    arena_free(arena);
}

TEST(agent_plan_file_round_trip_and_refusals) {
    Arena *arena = arena_new(0);
    AgentPlan p = {0};
    const char *why;
    agent_plan_write(&p, S(k_plan), S("toolu_1"), &why);
    agent_plan_comment(&p, 2, S("Also make check"), &why);
    agent_plan_comment(&p, AGENT_PLAN_WHOLE, S("ok"), &why);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    agent_plan_encode(&p, &w);
    Str json = {(const char *)out.items, out.len};
    AgentPlan back;
    CHECK(agent_plan_decode(json_parse(arena, json, NULL), &back));
    CHECK_EQ(back.version, 1);
    CHECK_STR(str_from_cstr(back.call), S("toolu_1"));
    CHECK_STR(str_from_cstr(back.text), S(k_plan));
    CHECK_EQ(back.comments.len, 2);
    if (back.comments.len == 2) {
        CHECK_EQ(back.comments.items[0].step, 2);
        CHECK_STR(str_from_cstr(back.comments.items[0].quote), S("Checking"));
        CHECK_EQ(back.comments.items[1].step, AGENT_PLAN_WHOLE);
    }
    agent_plan_free(&back);
    static const char *const bad[] = {
        "[]",
        "{\"version\":0,\"approved\":0,\"call\":\"\",\"text\":\"x\",\"comments\":[]}",
        "{\"version\":1,\"approved\":2,\"call\":\"\",\"text\":\"x\",\"comments\":[]}",
        "{\"version\":1,\"approved\":0,\"call\":\"\",\"text\":\" \",\"comments\":[]}",
        "{\"version\":1.5,\"approved\":0,\"call\":\"\",\"text\":\"x\",\"comments\":[]}",
        "{\"version\":1,\"approved\":0,\"call\":\"\",\"text\":\"x\"}",
        "{\"version\":1,\"approved\":0,\"call\":\"\",\"text\":\"x\",\"comments\":[{\"step\":-2,"
        "\"quote\":\"\",\"text\":\"t\"}]}",
        "{\"version\":1,\"approved\":0,\"call\":\"\",\"text\":\"x\",\"comments\":[{\"step\":0,"
        "\"quote\":\"\",\"text\":\"\"}]}",
        "{\"version\":1,\"approved\":0,\"call\":\"a\\u0000b\",\"text\":\"x\",\"comments\":[]}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!agent_plan_decode(json_parse(arena, str_from_cstr(bad[i]), NULL), &back));
        CHECK(!back.text && !back.comments.len);
    }
    array_free(&out);
    agent_plan_free(&p);
    arena_free(arena);
}

// n bytes of c, in the arena.
static Str repeated(Arena *arena, char c, usize n) {
    char *s = arena_alloc_n(arena, char, n);
    memset(s, c, n);
    return (Str){s, n};
}

TEST(agent_plan_fences_and_titles) {
    Arena *arena = arena_new(0);
    AgentPlanStep steps[8];
    // A fence may follow up to three spaces; it closes with as many of its character or more.
    CHECK_EQ(agent_plan_steps(S("   ```\n1. in a fence never closed\n"), steps, 8), 0);
    CHECK_EQ(agent_plan_steps(S(" ```\n1. in a fence never closed\n"), steps, 8), 0);
    CHECK_EQ(agent_plan_steps(S("    ```\n1. after four spaces\n"), steps, 8), 1);
    CHECK_EQ(agent_plan_steps(S("````\n1. in\n```\n2. in\n````\n3. out\n"), steps, 8), 1);
    CHECK_EQ(agent_plan_steps(S("~~~\n1. in\n```\n2. in\n~~~\n3. out\n"), steps, 8), 1);
    CHECK_EQ(agent_plan_steps(S("``\n1. two are not a fence\n"), steps, 8), 1);
    CHECK_EQ(steps_exactly(S("  "), steps), 0);
    CHECK_EQ(steps_exactly(S("```"), steps), 0);
    // A title is cut at 200 bytes, on a character's boundary.
    Str plan = str_fmt(arena, "1. %.*s\n", STR_ARG(repeated(arena, 'a', 300)));
    CHECK_EQ(agent_plan_steps(plan, steps, 8), 1);
    CHECK_EQ(agent_plan_step_title(plan, steps[0]).len, 200);
    Str accents = S("");
    for (u32 i = 0; i < 150; i++) accents = str_fmt(arena, "%.*s\xc3\xa9", STR_ARG(accents));
    plan = str_fmt(arena, "1. a%.*s\n", STR_ARG(accents));
    CHECK_EQ(agent_plan_steps(plan, steps, 8), 1);
    Str title = agent_plan_step_title(plan, steps[0]);
    CHECK_EQ(title.len, 199);
    CHECK(utf8_valid(title));
    // Exactly 200 bytes, with nothing after them: nothing is read past the text.
    char *exact = malloc(203);
    memcpy(exact, "1. ", 3);
    memset(exact + 3, 'b', 200);
    plan = (Str){exact, 203};
    CHECK_EQ(agent_plan_steps(plan, steps, 8), 1);
    CHECK_EQ(agent_plan_step_title(plan, steps[0]).len, 200);
    free(exact);
    arena_free(arena);
}

TEST(agent_plan_limits) {
    Arena *arena = arena_new(0);
    AgentPlan p = {0};
    const char *why = NULL;
    CHECK(!agent_plan_write(&p, repeated(arena, 'x', AGENT_PLAN_MAX + 1), S("c"), &why));
    CHECK(why && strstr(why, "256 KB"));
    CHECK_EQ(p.version, 0);
    CHECK(!p.text);
    CHECK(agent_plan_write(&p, repeated(arena, 'x', AGENT_PLAN_MAX), S("a-long-call"), &why));
    CHECK_EQ(p.version, 1);
    // The call of the last version alone.
    CHECK(agent_plan_write(&p, S("1. a\n2. b\n"), S("c"), &why));
    CHECK_STR(str_from_cstr(p.call), S("c"));
    CHECK(agent_plan_comment(&p, 0, repeated(arena, 'y', AGENT_PLAN_COMMENT_MAX), &why));
    CHECK(!agent_plan_comment(&p, 0, repeated(arena, 'y', AGENT_PLAN_COMMENT_MAX + 1), &why));
    CHECK(why && strstr(why, "8 KB"));
    CHECK(!agent_plan_comment(&p, 0, S("a\0b"), &why));
    CHECK(agent_plan_comment(&p, 0,
                             S("a\x01"
                               "b"),
                             &why));
    while (p.comments.len < AGENT_PLAN_COMMENTS_MAX) CHECK(agent_plan_comment(&p, 1, S("z"), &why));
    CHECK(!agent_plan_comment(&p, 1, S("one more"), &why));
    CHECK(why && strstr(why, "as many comments"));
    CHECK_EQ(p.comments.len, AGENT_PLAN_COMMENTS_MAX);
    // Out of range: nothing.
    CHECK(!agent_plan_uncomment(&p, (u32)p.comments.len));
    CHECK_EQ(agent_plan_comment_step(&p, (u32)p.comments.len), -1);
    CHECK_EQ(agent_plan_comment_step(&p, 1000), -1);
    agent_plan_free(&p);
    // A comment on a step no longer there, with as many steps as are told apart: nothing past
    // them is read, in the card as in finding the step.
    CHECK(agent_plan_write(&p, S("1. gone\n"), S("c"), &why));
    CHECK(agent_plan_comment(&p, 0, S("old"), &why));
    Str many = S("");
    for (u32 i = 0; i < AGENT_PLAN_STEPS_MAX; i++)
        many = str_fmt(arena, "%.*s1. s%u\n", STR_ARG(many), i);
    CHECK(agent_plan_write(&p, many, S("c"), &why));
    CHECK_EQ(agent_plan_comment_step(&p, 0), -1);
    CHECK(str_find(agent_plan_card(&p, arena, true, false), S("[Comment](wye-plan:comment:200)")) !=
          STR_NPOS);
    agent_plan_free(&p);
    arena_free(arena);
}

TEST(agent_plan_card_with_every_kind_of_comment) {
    Arena *arena = arena_new(0);
    AgentPlan p = {0};
    const char *why;
    agent_plan_write(&p, S("Intro\n1. a\n2. b\n"), S("c"), &why);
    agent_plan_comment(&p, 1, S("old"), &why);
    agent_plan_write(&p, S("Intro\n1. a  \n\n2. c\n"), S("c"), &why);
    agent_plan_comment(&p, 0, S("x"), &why);
    agent_plan_comment(&p, 0, S("y1\ny2\ny3"), &why);
    agent_plan_comment(&p, AGENT_PLAN_WHOLE, S("w"), &why);
    CHECK_STR(agent_plan_card(&p, arena, true, false),
              S("**Plan, version 2** \xc2\xb7 [Open as a document](wye-plan:open)\n\n"
                "Intro\n"
                "1. a\n\n"
                "   > x\n   > [Remove](wye-plan:remove:2)\n\n"
                "   > y1\n   > y2\n   > y3\n   > [Remove](wye-plan:remove:3)\n\n"
                "   [Comment](wye-plan:comment:1)\n\n"
                "2. c\n\n"
                "   [Comment](wye-plan:comment:2)\n\n"
                "**On the whole plan**\n\n"
                "> w\n> [Remove](wye-plan:remove:4)\n\n"
                "**On an earlier version**\n\n"
                "> *On \"b\":*\n> old\n> [Remove](wye-plan:remove:1)\n\n"
                "[Comment on the plan](wye-plan:comment:all) \xc2\xb7 [Revise](wye-plan:revise) "
                "\xc2\xb7 [Proceed](wye-plan:proceed)\n"));
    CHECK_STR(agent_plan_feedback(&p, arena, PLAN_VERDICT_PROCEED),
              S("I approve your plan (version 2). Carry it out now.\n\n"
                "My comments on it:\n"
                "\nOn a step of an earlier version, \"b\":\n> old\n"
                "\nOn step 1, \"a\":\n> x\n"
                "\nOn step 1, \"a\":\n> y1\n> y2\n> y3\n"
                "\nOn the whole plan:\n> w\n"));
    agent_plan_free(&p);
    arena_free(arena);
}

// A plan in a thread's file, with `call` and `comments` as given.
static bool decodes(Arena *arena, Str call, Str comments) {
    Str json = str_fmt(arena,
                       "{\"version\":1,\"approved\":0,\"call\":\"%.*s\",\"text\":\"1. a\","
                       "\"comments\":%.*s}",
                       STR_ARG(call), STR_ARG(comments));
    AgentPlan p;
    bool ok = agent_plan_decode(json_parse(arena, json, NULL), &p);
    agent_plan_free(&p);
    return ok;
}

// n comments on step `step`, each quoting `quote`.
static Str comments_json(Arena *arena, u32 n, i64 step, Str quote) {
    Str out = S("[");
    for (u32 i = 0; i < n; i++)
        out = str_fmt(arena, "%.*s%s{\"step\":%lld,\"quote\":\"%.*s\",\"text\":\"t\"}",
                      STR_ARG(out), i ? "," : "", (long long)step, STR_ARG(quote));
    return str_fmt(arena, "%.*s]", STR_ARG(out));
}

TEST(agent_plan_decode_limits) {
    Arena *arena = arena_new(0);
    Str one = comments_json(arena, 1, 0, S("a"));
    CHECK(decodes(arena, repeated(arena, 'c', 79), one));
    CHECK(!decodes(arena, repeated(arena, 'c', 80), one));
    CHECK(decodes(arena, S(""), comments_json(arena, AGENT_PLAN_COMMENTS_MAX, 0, S("a"))));
    CHECK(!decodes(arena, S(""), comments_json(arena, AGENT_PLAN_COMMENTS_MAX + 1, 0, S("a"))));
    CHECK(decodes(arena, S(""), comments_json(arena, 1, AGENT_PLAN_STEPS_MAX - 1, S("a"))));
    CHECK(!decodes(arena, S(""), comments_json(arena, 1, AGENT_PLAN_STEPS_MAX, S("a"))));
    CHECK(decodes(arena, S(""), comments_json(arena, 1, 0, repeated(arena, 'q', 200))));
    CHECK(!decodes(arena, S(""), comments_json(arena, 1, 0, repeated(arena, 'q', 201))));
    CHECK(!decodes(arena, S(""), S("[{\"step\":0,\"quote\":1,\"text\":\"t\"}]")));
    CHECK(!decodes(arena, S(""), S("{}")));
    CHECK(!decodes(arena, S(""), S("\"x\"")));
    // Every comment is checked, not the first alone.
    CHECK(!decodes(arena, S(""),
                   S("[{\"step\":0,\"quote\":\"a\",\"text\":\"t\"},"
                     "{\"step\":0,\"quote\":\"a\",\"text\":\" \"}]")));
    // A comment's text is kept trimmed, as one written in the panel.
    Str json = S("{\"version\":1,\"approved\":0,\"call\":\"\",\"text\":\"1. a\",\"comments\":"
                 "[{\"step\":0,\"quote\":\"a\",\"text\":\" t \\n\"}]}");
    AgentPlan p;
    CHECK(agent_plan_decode(json_parse(arena, json, NULL), &p));
    if (p.comments.len == 1) CHECK_STR(str_from_cstr(p.comments.items[0].text), S("t"));
    agent_plan_free(&p);
    arena_free(arena);
}
