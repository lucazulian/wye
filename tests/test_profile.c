#include "test.h"

#include "ai/profile.h"
#include "ai/tools.h"

#include <stdio.h>
#include <string.h>

// The tools a profile offers, by name, joined by ','.
static Str offered(const AiProfile *p, Arena *a) {
    u32 count;
    const AiTool *tools = tools_builtin(&count);
    Str out = S("");
    for (u32 i = 0; i < count; i++)
        if (ai_profile_offers(p, tools[i].name))
            out =
                str_fmt(a, "%.*s%s%.*s", STR_ARG(out), out.len ? "," : "", STR_ARG(tools[i].name));
    return out;
}

static JsonValue *parse(Arena *a, const char *json) {
    JsonValue *v = json_parse(a, str_from_cstr(json), NULL);
    CHECK(v != NULL);
    return v;
}

TEST(ai_profile_defaults) {
    ArenaMark scratch = scratch_begin(NULL);
    AiProfiles p;
    ai_profiles_default(&p);
    CHECK_EQ(p.count, 3);
    CHECK_EQ(p.chosen, 0);
    CHECK_STR(str_from_cstr(p.items[0].id), S("write"));
    CHECK_STR(str_from_cstr(p.items[0].name), S("Write"));
    CHECK_STR(str_from_cstr(p.items[1].name), S("Ask"));
    CHECK_STR(str_from_cstr(p.items[2].name), S("Minimal"));
    CHECK_STR(offered(&p.items[0], scratch.arena),
              S("list_files,read_file,search,edit_file,write_file,delete_file,rename_file,"
                "run_command,write_plan,delegate,generate_image,web_fetch,web_search,"
                "browser_open,browser_snapshot,browser_click,browser_type,browser_press,"
                "browser_select,browser_scroll,browser_back,browser_wait,browser_screenshot,"
                "browser_console,browser_evaluate,browser_upload,browser_pages"));
    // Ask writes a plan for review (in plan mode), and gives nothing to a thread that could
    // change files, nor makes pictures. Of the web it has what reads a page.
    CHECK_STR(offered(&p.items[1], scratch.arena),
              S("list_files,read_file,search,write_plan,web_fetch,web_search,browser_open,"
                "browser_snapshot,browser_scroll,browser_back,browser_wait,browser_screenshot,"
                "browser_console,browser_pages"));
    CHECK_STR(offered(&p.items[2], scratch.arena), S(""));
    // The servers' tools: only with write.
    CHECK(ai_profile_offers(&p.items[0], S("github__search")));
    CHECK(!ai_profile_offers(&p.items[1], S("github__search")));
    CHECK(!ai_profile_offers(&p.items[2], S("github__search")));
    // A name that is neither a built-in tool nor a server's.
    CHECK(!ai_profile_offers(&p.items[0], S("unknown")));
    CHECK_EQ(ai_profile_find(&p, S("write")), 0);
    CHECK_EQ(ai_profile_find(&p, S("ask")), 1);
    CHECK_EQ(ai_profile_find(&p, S("minimal")), 2);
    CHECK_EQ(ai_profile_find(&p, S("Ask")), -1);
    CHECK_EQ(ai_profile_find(&p, S("")), -1);
    // Nothing in the settings: the defaults.
    AiProfiles q;
    ai_profiles_load(&q, NULL);
    CHECK_EQ(q.count, p.count);
    CHECK_EQ(q.chosen, p.chosen);
    for (u32 i = 0; i < 3; i++) {
        CHECK_STR(str_from_cstr(q.items[i].id), str_from_cstr(p.items[i].id));
        CHECK_EQ(q.items[i].tools_off, p.items[i].tools_off);
        CHECK_EQ(q.items[i].mcp_off, p.items[i].mcp_off);
    }
    scratch_end(scratch);
}

// A profile of the settings with a built-in's id replaces it, in its place; a new one goes
// after them; default_profile chooses.
TEST(ai_profile_override_and_custom) {
    ArenaMark scratch = scratch_begin(NULL);
    AiProfiles p;
    ai_profiles_load(&p, parse(scratch.arena,
                               "{\"default_profile\": \"review\", \"profiles\": {"
                               "\"ask\": {\"name\": \"Ask more\", \"tools\": {\"read_file\": "
                               "true, \"run_command\": true}, \"enable_all_context_servers\": "
                               "true},"
                               "\"review\": {\"name\": \"Review\", \"tools\": {\"read_file\": "
                               "true, \"search\": true, \"edit_file\": false, \"nope\": true}}}}"));
    CHECK_EQ(p.count, 4);
    CHECK_EQ(p.chosen, 3);
    CHECK_STR(str_from_cstr(p.items[1].id), S("ask"));
    CHECK_STR(str_from_cstr(p.items[1].name), S("Ask more"));
    CHECK_STR(offered(&p.items[1], scratch.arena), S("read_file,run_command"));
    CHECK(ai_profile_offers(&p.items[1], S("s__t")));
    CHECK_STR(str_from_cstr(p.items[3].id), S("review"));
    CHECK_STR(offered(&p.items[3], scratch.arena), S("read_file,search"));
    CHECK(p.items[3].mcp_off);
    // Without a name, the id; a tool set twice: the last one counts.
    ai_profiles_load(&p, parse(scratch.arena,
                               "{\"default_profile\": \"nope\", \"profiles\": {\"bare\": "
                               "{\"tools\": {\"search\": true, \"search\": false, "
                               "\"list_files\": 1}}}}"));
    CHECK_EQ(p.chosen, 0);
    CHECK_STR(str_from_cstr(p.items[3].name), S("bare"));
    CHECK_STR(offered(&p.items[3], scratch.arena), S(""));
    ai_profiles_load(&p, parse(scratch.arena, "{\"default_profile\": \"minimal\"}"));
    CHECK_EQ(p.chosen, 2);
    // The first built-in is replaced in its place too.
    ai_profiles_load(&p, parse(scratch.arena, "{\"profiles\": {\"write\": {\"name\": \"W\", "
                                              "\"tools\": {\"search\": true}}}}"));
    CHECK_EQ(p.count, 3);
    CHECK_STR(str_from_cstr(p.items[0].name), S("W"));
    CHECK_STR(offered(&p.items[0], scratch.arena), S("search"));
    scratch_end(scratch);
}

// What is not an object is passed over; ids too long or empty too; names are cut at a
// character; past AI_PROFILES_MAX the rest are ignored.
TEST(ai_profile_limits) {
    ArenaMark scratch = scratch_begin(NULL);
    AiProfiles p;
    ai_profiles_load(&p, parse(scratch.arena,
                               "{\"profiles\": {\"a\": 3, \"\": {}, "
                               "\"0123456789012345678901234567890\": {}, "
                               "\"01234567890123456789012345678901\": {}, "
                               "\"n\": {\"name\": \"\"}, \"x\": {\"tools\": [\"read_file\"]}, "
                               "\"nul\\u0000id\": {}, \"one\\u0001\": {\"name\": \"y\"}}}"));
    CHECK_EQ(p.count, 7);
    CHECK_STR(str_from_cstr(p.items[6].name), S("y"));
    CHECK_STR(str_from_cstr(p.items[3].id), S("0123456789012345678901234567890"));
    CHECK_STR(str_from_cstr(p.items[4].name), S("n"));
    CHECK_STR(offered(&p.items[5], scratch.arena), S(""));
    ai_profiles_load(&p, parse(scratch.arena, "{\"profiles\": []}"));
    CHECK_EQ(p.count, 3);
    // A name of 62 ASCII bytes and a two-byte character: the character does not fit.
    Str name = S("");
    for (int i = 0; i < 62; i++) name = str_concat(scratch.arena, name, S("n"));
    Str json = str_fmt(scratch.arena, "{\"profiles\": {\"long\": {\"name\": \"%.*s\xc3\xa9\"}}}",
                       STR_ARG(name));
    ai_profiles_load(&p, json_parse(scratch.arena, json, NULL));
    CHECK_STR(str_from_cstr(p.items[3].name), name);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "profiles");
    json_begin_object(&w);
    for (int i = 0; i < 20; i++) {
        char id[16];
        snprintf(id, sizeof id, "p%d", i);
        json_key(&w, id);
        json_begin_object(&w);
        json_end_object(&w);
    }
    json_end_object(&w);
    json_end_object(&w);
    ai_profiles_load(&p, json_parse(scratch.arena, (Str){(const char *)b.items, b.len}, NULL));
    array_free(&b);
    CHECK_EQ(p.count, AI_PROFILES_MAX);
    CHECK_STR(str_from_cstr(p.items[AI_PROFILES_MAX - 1].id), S("p12"));
    CHECK_EQ(ai_profile_find(&p, S("p13")), -1);
    scratch_end(scratch);
}

// Ask reads: of the web and the browser it has the tools that read a page, and none that
// clicks, types, runs a script or gives a file.
TEST(ai_profile_ask_reads_pages_and_acts_on_none) {
    AiProfiles p;
    ai_profiles_default(&p);
    const AiProfile *ask = &p.items[ai_profile_find(&p, S("ask"))];
    const AiProfile *write = &p.items[ai_profile_find(&p, S("write"))];
    static const char *const reads[] = {
        "web_fetch",    "web_search",   "browser_open",       "browser_snapshot", "browser_scroll",
        "browser_back", "browser_wait", "browser_screenshot", "browser_console",  "browser_pages"};
    static const char *const acts[] = {"browser_click",  "browser_type",     "browser_press",
                                       "browser_select", "browser_evaluate", "browser_upload"};
    for (usize i = 0; i < ARRAY_LEN(reads); i++) {
        CHECK(ai_profile_offers(ask, str_from_cstr(reads[i])));
        CHECK(!tool_acts_on_a_page(str_from_cstr(reads[i])));
    }
    for (usize i = 0; i < ARRAY_LEN(acts); i++) {
        CHECK(!ai_profile_offers(ask, str_from_cstr(acts[i])));
        CHECK(ai_profile_offers(write, str_from_cstr(acts[i])));
        CHECK(tool_acts_on_a_page(str_from_cstr(acts[i])));
    }
    CHECK(!tool_acts_on_a_page(S("edit_file")));
}
