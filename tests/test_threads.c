// Tests of the agent's threads as they outlive a run (ai/thread_file), and of what a thread is
// doing as the person and scripts see it.
#include "test.h"

#include "ai/thread_file.h"
#include "base/base64.h"
#include "platform/os.h"

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>

// A private folder under the system's temporary one; removed by the caller with rm_tree.
static char *temp_dir(Arena *arena) {
    const char *tmp = getenv("TMPDIR");
    char *path =
        str_cstr(arena, str_fmt(arena, "%s/wye-threads-XXXXXX", tmp && *tmp ? tmp : "/tmp"));
    return mkdtemp(path);
}

static void rm_tree(const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    Str cmd = str_fmt(scratch.arena, "rm -rf '%s'", path);
    int status = system(str_cstr(scratch.arena, cmd));
    (void)status;
    scratch_end(scratch);
}

static Str note_text(const Note *n) {
    return (Str){(const char *)n->text.items, n->text.len};
}

// A thread with something of everything: notes of each kind, a conversation with a call and
// its answer, a message waiting and a draft.
static void sample(ThreadRecord *r) {
    *r = (ThreadRecord){0};
    thread_new_id(r->id, sizeof r->id);
    snprintf(r->name, sizeof r->name, "Fix the parser");
    snprintf(r->model, sizeof r->model, "claude-test");
    snprintf(r->root, sizeof r->root, "/p/roj");
    snprintf(r->worktree, sizeof r->worktree, "/data/worktrees/1/fix-the-parser");
    snprintf(r->branch, sizeof r->branch, "wye/fix-the-parser");
    snprintf(r->mode, sizeof r->mode, "ask");
    snprintf(r->review, sizeof r->review, "main");
    snprintf(r->proposals, sizeof r->proposals, "1:accepted,2:dismissed");
    thread_new_id(r->parent, sizeof r->parent);
    const char *why;
    agent_plan_write(&r->plan, S("1. Fix it\n2. Test it\n"), S("call_0"), &why);
    agent_plan_comment(&r->plan, 1, S("with a failing case first"), &why);
    r->created = 1700000000;
    r->updated = 1700000100;
    r->unseen = true;
    r->shown = true;
    r->order = 2;
    r->draft = (Str){strdup("half a th\xc3\xb6ught"), 14};
    transcript_add(&r->transcript, NOTE_USER, S("read a.c"));
    Note *tool = transcript_add(&r->transcript, NOTE_TOOL, S("read_file a.c"));
    tool->status = NOTE_DONE;
    snprintf(tool->id, sizeof tool->id, "call_1");
    array_append(&tool->detail, (const u8 *)"```\nint x;\n```", 14);
    transcript_add(&r->transcript, NOTE_ASSISTANT, S("It declares \"x\".\n\xe2\x9c\x93"));
    transcript_add(&r->transcript, NOTE_ERROR, S("overloaded"));
    AiMessage *m = ai_add_message(&r->conversation, false);
    ai_add_block(m, AI_TEXT, S("read a.c"), S(""), S(""), false);
    m = ai_add_message(&r->conversation, true);
    ai_add_block(m, AI_OPAQUE, S("{\"type\":\"thinking\"}"), S(""), S("thinking"), false);
    ai_add_block(m, AI_TOOL_USE, S("{\"path\":\"a.c\"}"), S("call_1"), S("read_file"), false);
    m = ai_add_message(&r->conversation, false);
    ai_add_block(m, AI_TOOL_RESULT, S("int x;"), S("call_1"), S(""), false);
    m = ai_add_message(&r->conversation, true);
    ai_add_block(m, AI_TEXT, S("It declares \"x\"."), S(""), S(""), false);
    queue_push(&r->queue, S("and then b.c"), S(""), NULL, 0);
}

TEST(threads_round_trip) {
    Arena *arena = arena_new(0);
    ThreadRecord r, back;
    sample(&r);
    ByteBuf json = {0};
    thread_encode(&r, &json);
    Str why = S("");
    CHECK(thread_decode((Str){(const char *)json.items, json.len}, &back, arena, &why));
    CHECK_STR(str_from_cstr(back.id), str_from_cstr(r.id));
    CHECK_STR(str_from_cstr(back.name), S("Fix the parser"));
    CHECK_STR(str_from_cstr(back.branch), S("wye/fix-the-parser"));
    CHECK_STR(str_from_cstr(back.worktree), S("/data/worktrees/1/fix-the-parser"));
    CHECK_STR(str_from_cstr(back.mode), S("ask"));
    CHECK_STR(str_from_cstr(back.review), S("main"));
    CHECK_STR(str_from_cstr(back.proposals), S("1:accepted,2:dismissed"));
    // The thread that delegated it, and its plan with the comments not sent yet.
    CHECK_STR(str_from_cstr(back.parent), str_from_cstr(r.parent));
    CHECK_STR(str_from_cstr(back.plan.text ? back.plan.text : ""), S("1. Fix it\n2. Test it\n"));
    CHECK_EQ(back.plan.comments.len, 1);
    CHECK_EQ(back.updated, 1700000100);
    CHECK(back.unseen && back.shown && !back.archived);
    CHECK_EQ(back.order, 2);
    CHECK_STR(back.draft, r.draft);
    CHECK_STR(str_from_cstr(back.seen), S(""));
    CHECK_EQ(back.transcript.notes.len, 4);
    if (back.transcript.notes.len == 4) {
        CHECK_EQ(back.transcript.notes.items[1].kind, NOTE_TOOL);
        CHECK_EQ(back.transcript.notes.items[1].status, NOTE_DONE);
        CHECK_STR(str_from_cstr(back.transcript.notes.items[1].id), S("call_1"));
        CHECK_EQ(back.transcript.notes.items[1].detail.len, 14);
        CHECK_STR(note_text(&back.transcript.notes.items[2]),
                  S("It declares \"x\".\n\xe2\x9c\x93"));
    }
    CHECK_EQ(back.conversation.messages.len, 4);
    if (back.conversation.messages.len == 4) {
        const AiMessage *m = &back.conversation.messages.items[1];
        CHECK(m->assistant);
        CHECK_EQ(m->blocks.len, 2);
        CHECK_EQ(m->blocks.items[1].kind, AI_TOOL_USE);
        CHECK_STR(str_from_cstr(m->blocks.items[1].name), S("read_file"));
        CHECK_STR(str_from_cstr(m->blocks.items[0].text), S("{\"type\":\"thinking\"}"));
    }
    CHECK_EQ(back.queue.items.len, 1);
    // The thread was not working on what waits: it goes when the person says.
    CHECK(back.queue.held);
    // Written again, the same bytes.
    ByteBuf again = {0};
    thread_encode(&back, &again);
    CHECK_STR(((Str){(const char *)again.items, again.len}),
              ((Str){(const char *)json.items, json.len}));
    array_free(&again);
    thread_record_free(&back);
    // The worktree its agent made, however short its names.
    snprintf(r.seen, sizeof r.seen, "/");
    snprintf(r.seen_branch, sizeof r.seen_branch, "x");
    array_clear(&json);
    thread_encode(&r, &json);
    CHECK(thread_decode((Str){(const char *)json.items, json.len}, &back, arena, &why));
    CHECK_STR(str_from_cstr(back.seen), S("/"));
    CHECK_STR(str_from_cstr(back.seen_branch), S("x"));
    thread_record_free(&back);
    // Too long to be a folder or a branch: the file is not read, rather than read in part.
    const char *keys[] = {"seen_worktree", "seen_branch"};
    for (int k = 0; k < 2; k++) {
        ByteBuf bad = {0};
        array_append(&bad, json.items, json.len - 1);
        Str key = str_fmt(arena, ",\"%s\":\"", keys[k]);
        array_append(&bad, (const u8 *)key.ptr, key.len);
        for (int i = 0; i < 1100; i++) array_append(&bad, (const u8 *)"a", 1);
        array_append(&bad, (const u8 *)"\"}", 2);
        if (thread_decode((Str){(const char *)bad.items, bad.len}, &back, arena, &why)) {
            test_fail(__FILE__, __LINE__, "read: %s too long", keys[k]);
            thread_record_free(&back);
        }
        array_free(&bad);
    }
    array_free(&json);
    thread_record_free(&r);
    arena_free(arena);
}

// When each note was said outlives the run; a file from before says nothing of it, and a
// time that cannot be one is taken as unknown.
TEST(threads_keep_when_notes_were_said) {
    Arena *arena = arena_new(0);
    ThreadRecord r, back;
    sample(&r);
    static const i64 at[] = {1765900000000, 1765900001000, 1765900004000, 0};
    static const i64 until[] = {1765900000000, 1765900003500, 1765900009000, 0};
    for (usize i = 0; i < 4; i++) {
        r.transcript.notes.items[i].at = at[i];
        r.transcript.notes.items[i].until = until[i];
    }
    ByteBuf json = {0};
    thread_encode(&r, &json);
    Str why;
    CHECK(thread_decode((Str){(const char *)json.items, json.len}, &back, arena, &why));
    CHECK_EQ(back.transcript.notes.len, 4);
    for (usize i = 0; i < back.transcript.notes.len && i < 4; i++) {
        CHECK_EQ(back.transcript.notes.items[i].at, at[i]);
        CHECK_EQ(back.transcript.notes.items[i].until, until[i]);
    }
    thread_record_free(&back);
    static const char *const files[] = {
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":\"hi\"}]}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":\"hi\","
        "\"at\":-5,\"until\":-9}]}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":\"hi\","
        "\"at\":\"noon\"}]}",
    };
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        CHECK(thread_decode(str_from_cstr(files[i]), &back, arena, &why));
        CHECK_EQ(back.transcript.notes.len, 1);
        if (back.transcript.notes.len == 1) {
            CHECK_EQ(back.transcript.notes.items[0].at, 0);
            CHECK_EQ(back.transcript.notes.items[0].until, 0);
        }
        thread_record_free(&back);
    }
    // A last change before the note began is taken as the beginning.
    CHECK(thread_decode(S("{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\","
                          "\"text\":\"hi\",\"at\":5000,\"until\":10}]}"),
                        &back, arena, &why));
    if (back.transcript.notes.len == 1) CHECK_EQ(back.transcript.notes.items[0].until, 5000);
    thread_record_free(&back);
    array_free(&json);
    thread_record_free(&r);
    arena_free(arena);
}

TEST(threads_interrupted_calls_are_answered) {
    Arena *arena = arena_new(0);
    ThreadRecord r;
    sample(&r);
    // Wye stopped while two calls ran: the conversation ends with the model's request.
    ai_conversation_free(&r.conversation);
    AiMessage *m = ai_add_message(&r.conversation, false);
    ai_add_block(m, AI_TEXT, S("go"), S(""), S(""), false);
    m = ai_add_message(&r.conversation, true);
    ai_add_block(m, AI_TOOL_USE, S("{}"), S("c1"), S("list_files"), false);
    ai_add_block(m, AI_TOOL_USE, S("{}"), S("c2"), S("list_files"), false);
    Note *n = transcript_add(&r.transcript, NOTE_TOOL, S("list_files"));
    n->status = NOTE_RUNNING;
    ByteBuf json = {0};
    thread_encode(&r, &json);
    ThreadRecord back;
    Str why;
    CHECK(thread_decode((Str){(const char *)json.items, json.len}, &back, arena, &why));
    CHECK_EQ(back.conversation.messages.len, 3);
    if (back.conversation.messages.len == 3) {
        const AiMessage *results = &back.conversation.messages.items[2];
        CHECK(!results->assistant);
        CHECK_EQ(results->blocks.len, 2);
        CHECK_EQ(results->blocks.items[0].kind, AI_TOOL_RESULT);
        CHECK_STR(str_from_cstr(results->blocks.items[1].id), S("c2"));
        CHECK(results->blocks.items[1].is_error);
    }
    CHECK_EQ(array_last(&back.transcript.notes).status, NOTE_FAILED);
    array_free(&json);
    thread_record_free(&back);
    thread_record_free(&r);
    arena_free(arena);
}

TEST(threads_refuse_what_is_not_one) {
    Arena *arena = arena_new(0);
    static const char *const bad[] = {
        "",
        "[]",
        "{\"version\":2,\"id\":\"a\"}",
        "{\"version\":1}",
        "{\"version\":1,\"id\":\"../../etc/passwd\"}",
        "{\"version\":1,\"id\":\"ABC\"}",
        "{\"version\":1,\"id\":\"a\",\"notes\":{}}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"shout\",\"text\":\"x\"}]}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":3}]}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":\"\\u0000\"}]}",
        "{\"version\":1,\"id\":\"a\",\"messages\":[{\"blocks\":[]}]}",
        "{\"version\":1,\"id\":\"a\",\"messages\":[{\"blocks\":[{\"kind\":\"tool_use\"}]}]}",
        "{\"version\":1,\"id\":\"a\",\"messages\":[{\"blocks\":[{\"kind\":\"x\"}]}]}",
        "{\"version\":1,\"id\":\"a\",\"branch\":7}",
        "{\"version\":1,\"id\":\"a\",\"notes\":[{\"kind\":\"user\",\"text\":\"ok\"}],\"root\":[1]}",
        "{\"version\":1,\"id\":\"a\",\"parent\":\"../x\"}",
        "{\"version\":1,\"id\":\"a\",\"plan\":{\"version\":1}}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        ThreadRecord r;
        Str why = S("");
        bool ok = thread_decode(str_from_cstr(bad[i]), &r, arena, &why);
        if (ok) test_fail(__FILE__, __LINE__, "decoded: %s", bad[i]);
        CHECK(why.len > 0);
    }
    // A name too long is cut on a character's edge; the other fields must fit.
    ByteBuf long_name = {0};
    array_append(&long_name, (const u8 *)"{\"version\":1,\"id\":\"a\",\"name\":\"", 30);
    for (int i = 0; i < 40; i++) array_append(&long_name, (const u8 *)"\xc3\xa9", 2);
    array_append(&long_name, (const u8 *)"\"}", 2);
    ThreadRecord r;
    Str why;
    CHECK(thread_decode((Str){(const char *)long_name.items, long_name.len}, &r, arena, &why));
    CHECK_EQ(strlen(r.name), 62);
    thread_record_free(&r);
    array_free(&long_name);
    arena_free(arena);
}

TEST(threads_saved_listed_loaded_deleted) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    CHECK(dir != NULL);
    char *threads = str_cstr(arena, str_fmt(arena, "%s/threads/abc", dir));
    ThreadSummary *list;
    CHECK_EQ(thread_list(threads, arena, &list), 0);
    char ids[3][40];
    for (int i = 0; i < 3; i++) {
        ThreadRecord r;
        sample(&r);
        r.updated = 1700000000 + i;
        r.archived = i == 0;
        if (i == 0) {
            // Its own worktree's branch comes first, however short.
            snprintf(r.branch, sizeof r.branch, "b");
            snprintf(r.seen_branch, sizeof r.seen_branch, "other");
        }
        if (i == 2) r.name[0] = 0; // titled from its first message
        if (i == 2) {
            // In the project's folder, but its agent was last at a worktree it made itself.
            r.root[0] = r.worktree[0] = r.branch[0] = 0;
            snprintf(r.seen, sizeof r.seen, "/p/roj/.claude/worktrees/rec");
            snprintf(r.seen_branch, sizeof r.seen_branch, "screen-recording");
        }
        memcpy(ids[i], r.id, sizeof ids[i]);
        CHECK(thread_save(threads, &r));
        thread_record_free(&r);
    }
    // A file that is not a thread is listed as broken; one whose name is not an id is not.
    CHECK(os_write_file(str_cstr(arena, str_fmt(arena, "%s/0000000000-deadbeef.json", threads)),
                        S("{\"version\":1,")));
    CHECK(os_write_file(str_cstr(arena, str_fmt(arena, "%s/NOT AN ID.json", threads)), S("{}")));
    u32 n = thread_list(threads, arena, &list);
    CHECK_EQ(n, 4);
    if (n == 4) {
        // The last updated first; the broken one, never updated, at the end.
        CHECK_STR(str_from_cstr(list[0].id), str_from_cstr(ids[2]));
        CHECK_STR(str_from_cstr(list[0].title), S("read a.c"));
        CHECK_STR(str_from_cstr(list[0].branch), S("screen-recording"));
        CHECK_STR(str_from_cstr(list[1].title), S("Fix the parser"));
        CHECK_STR(str_from_cstr(list[1].branch), S("wye/fix-the-parser"));
        CHECK(list[2].archived);
        CHECK_STR(str_from_cstr(list[2].branch), S("b"));
        CHECK(list[1].failed && list[1].unseen);
        CHECK_EQ(list[1].messages, 1);
        CHECK(list[3].broken);
    }
    ThreadRecord back;
    Str why;
    CHECK(thread_load(threads, ids[1], &back, arena, &why));
    CHECK_EQ(back.conversation.messages.len, 4);
    CHECK_STR(str_from_cstr(back.seen), S(""));
    thread_record_free(&back);
    CHECK(thread_load(threads, ids[2], &back, arena, &why));
    CHECK_STR(str_from_cstr(back.seen), S("/p/roj/.claude/worktrees/rec"));
    CHECK_STR(str_from_cstr(back.seen_branch), S("screen-recording"));
    CHECK_STR(str_from_cstr(back.branch), S(""));
    thread_record_free(&back);
    CHECK(!thread_load(threads, "../x", &back, arena, &why));
    CHECK(!thread_load(threads, "0000000000-deadbeef", &back, arena, &why));
    CHECK(thread_delete(threads, ids[1]));
    CHECK(!thread_load(threads, ids[1], &back, arena, &why));
    CHECK_EQ(thread_list(threads, arena, &list), 3);
    rm_tree(dir);
    arena_free(arena);
}

TEST(threads_ids_differ) {
    char a[40], b[40];
    thread_new_id(a, sizeof a);
    thread_new_id(b, sizeof b);
    CHECK(strcmp(a, b) != 0);
    CHECK(thread_id_valid(str_from_cstr(a)));
    CHECK(!thread_id_valid(S("")));
    CHECK(!thread_id_valid(S("a/b")));
    CHECK(!thread_id_valid(S("a.json")));
}

// A thread's title, when it has no name: the first line of what the person wrote that holds
// words. An agent telling a session again may start a message with blank lines and a picture.
static void title_of(const char *const *users, u32 n, const char *name, char *out, usize cap) {
    Transcript t = {0};
    for (u32 i = 0; i < n; i++) transcript_add(&t, NOTE_USER, str_from_cstr(users[i]));
    thread_title(str_from_cstr(name), &t, out, cap);
    transcript_clear(&t);
}

TEST(threads_title_from_first_words) {
    char out[96];
    title_of(NULL, 0, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("New Thread"));
    const char *plain[] = {"fix the build"};
    title_of(plain, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("fix the build"));
    title_of(plain, 1, "Mine", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("Mine"));
    const char *picture[] = {"\n\n![image](</tmp/a.png>)\n\n  what is this?\nmore"};
    title_of(picture, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("what is this?"));
    // Only a picture in the first message: the next one's words.
    const char *then[] = {"\n\n![image](</tmp/a.png>)", "[Request interrupted]\n\nok"};
    title_of(then, 2, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("[Request interrupted]"));
    const char *only[] = {"\n![image](</tmp/a.png>)\n"};
    title_of(only, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("Image"));
    const char *blank[] = {"\n   \n"};
    title_of(blank, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("New Thread"));
    // Long: cut at a character, with an ellipsis.
    const char *longer[] = {"\nun messaggio molto più lungo di ventotto caratteri"};
    title_of(longer, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("un messaggio molto più lung\xe2\x80\xa6"));
    // The cut falls inside a character: it goes back to the character's start.
    const char *accent[] = {"aaaaaaaaaaaaaaaaaaaaaaaaaaa\xc3\xa8\xc3\xa8"};
    title_of(accent, 1, "", out, sizeof out);
    CHECK_STR(str_from_cstr(out), S("aaaaaaaaaaaaaaaaaaaaaaaaaaa\xe2\x80\xa6"));
    // A small room keeps space for the ellipsis and the end of the string.
    char small[8];
    title_of(plain, 1, "", small, sizeof small);
    CHECK_STR(str_from_cstr(small), S("fix \xe2\x80\xa6"));
    char tiny[5];
    const char *wide[] = {"\xc3\xa8x"};
    title_of(wide, 1, "", tiny, sizeof tiny);
    CHECK_STR(str_from_cstr(tiny), S("\xe2\x80\xa6"));
    // No room for a character at all, on text that does not start with one.
    char least[4];
    const char *broken[] = {"\x80x"};
    title_of(broken, 1, "", least, sizeof least);
    CHECK_STR(str_from_cstr(least), S("\xe2\x80\xa6"));
}

TEST(threads_states) {
    ThreadState s;
    for (u32 i = 0; i < THREAD_STATE_COUNT; i++) {
        CHECK(thread_state_parse(str_from_cstr(thread_state_name((ThreadState)i)), &s));
        CHECK_EQ(s, i);
    }
    CHECK(!thread_state_parse(S("sleeping"), &s));
    CHECK(thread_state_wants_person(THREAD_ASKING));
    CHECK(thread_state_wants_person(THREAD_DONE));
    CHECK(!thread_state_wants_person(THREAD_WORKING));
    CHECK(!thread_state_wants_person(THREAD_IDLE));
}

// --- a worktree per thread --------------------------------------------------------------------

#include "workspace/git.h"
#include "workspace/worktree.h"

static bool git_ok(Arena *arena, const char *dir, const char *const *args) {
    GitResult r = git_run(arena, dir, args);
    if (r.code != 0) test_fail(__FILE__, __LINE__, "git %s: %.*s", args[0], STR_ARG(r.err));
    return r.code == 0;
}

// A repository with one commit on "main", in a fresh folder.
static char *repo_new(Arena *arena, char **top) {
    char *dir = temp_dir(arena);
    char resolved[1024];
    if (!dir || !realpath(dir, resolved)) return NULL;
    *top = str_cstr(arena, str_fmt(arena, "%s/repo", resolved));
    os_make_dir(*top);
    git_ok(arena, *top, (const char *const[]){"init", "--quiet", "-b", "main", NULL});
    git_ok(arena, *top, (const char *const[]){"config", "user.email", "t@example.com", NULL});
    git_ok(arena, *top, (const char *const[]){"config", "user.name", "T", NULL});
    git_ok(arena, *top, (const char *const[]){"config", "commit.gpgsign", "false", NULL});
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/a.txt", *top)), S("one\n"));
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/.gitignore", *top)), S(".env\nmodels/\n"));
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/.env", *top)), S("SECRET=1\n"));
    git_ok(arena, *top, (const char *const[]){"add", "a.txt", ".gitignore", NULL});
    git_ok(arena, *top, (const char *const[]){"commit", "--quiet", "-m", "first", NULL});
    return str_cstr(arena, str_from_cstr(resolved));
}

TEST(worktree_names) {
    Arena *arena = arena_new(0);
    CHECK_STR(worktree_slug(arena, S("Fix the Parser!")), S("fix-the-parser"));
    CHECK_STR(worktree_slug(arena, S("  --  ")), S("thread"));
    CHECK_STR(worktree_slug(arena, S("caf\xc3\xa9 ol\xc3\xa9")), S("caf-ol"));
    CHECK(worktree_slug(arena, S("a very long title that goes on and on and on and on")).len <= 40);
    CHECK(worktree_branch_valid(S("wye/fix-the-parser")));
    static const char *const bad[] = {"",       "-x",   ".x",    "a..b", "a b",  "a~1", "a^",
                                      "a:b",    "a?",   "a*",    "a[",   "a\\b", "a/",  "a.",
                                      "a.lock", "a//b", "a@{1}", "@",    "a/.b"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        if (worktree_branch_valid(str_from_cstr(bad[i])))
            test_fail(__FILE__, __LINE__, "taken: \"%s\"", bad[i]);
    Str links[8];
    u32 n =
        worktree_parse_links(arena,
                             S("# kept beside every checkout\n.env\nmodels/ # big\n/etc/passwd\n"
                               "../outside\na/../b\n./x\n\n  config/local.json  \n"),
                             links, 8);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK_STR(links[0], S(".env"));
        CHECK_STR(links[1], S("models"));
        CHECK_STR(links[2], S("config/local.json"));
    }
    arena_free(arena);
}

// Three threads' worktrees on one repository: what one changes is not in another's, and a
// worktree is removed only when nothing in it would be lost.
TEST(worktree_add_check_remove) {
    Arena *arena = arena_new(0);
    char *top;
    char *dir = repo_new(arena, &top);
    CHECK(dir != NULL);
    if (!dir) return;
    Str repo, branch, why = S("");
    CHECK(worktree_repo_of(arena, top, &repo, &branch, &why));
    CHECK_STR(repo, str_from_cstr(top));
    CHECK_STR(branch, S("main"));
    char *paths[3];
    for (int i = 0; i < 3; i++) {
        paths[i] = str_cstr(arena, str_fmt(arena, "%s/worktrees/t%d", dir, i));
        char *b = str_cstr(arena, str_fmt(arena, "wye/t%d", i));
        CHECK(worktree_add(arena, top, paths[i], b, "main", &why));
    }
    CHECK(!worktree_add(arena, top, paths[0], "wye/again", "main", &why)); // there already
    CHECK(!worktree_add(arena, top, str_cstr(arena, str_fmt(arena, "%s/x", dir)), "bad name",
                        "main", &why));
    // Each has its own files.
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/a.txt", paths[0])), S("changed by t0\n"));
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/new.txt", paths[1])), S("t1\n"));
    Str text;
    CHECK(os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/a.txt", paths[1])), &text));
    CHECK_STR(text, S("one\n"));
    CHECK(!os_file_info(str_cstr(arena, str_fmt(arena, "%s/new.txt", paths[0]))).exists);
    GitResult diff = git_run(arena, paths[2], (const char *const[]){"status", "--porcelain", NULL});
    CHECK_STR(diff.out, S(""));

    // Unsafe: a change not committed; then a commit only there; safe again once on main.
    CHECK(worktree_unsafe(arena, paths[0], "main") != NULL);
    CHECK(worktree_unsafe(arena, paths[1], "main") != NULL); // an untracked file
    CHECK(worktree_unsafe(arena, paths[2], "main") == NULL);
    git_ok(arena, paths[0], (const char *const[]){"commit", "--quiet", "-am", "t0", NULL});
    const char *unsafe = worktree_unsafe(arena, paths[0], "main");
    CHECK(unsafe && strstr(unsafe, "neither"));
    // A base that git would read as an option ("--all" counts no commit) is never safe.
    CHECK(worktree_unsafe(arena, paths[0], "--all") != NULL);
    CHECK(worktree_unsafe(arena, paths[0], "") != NULL);
    CHECK(!worktree_remove(arena, top, paths[1], &why)); // git refuses too
    git_ok(arena, top, (const char *const[]){"merge", "--quiet", "--ff-only", "wye/t0", NULL});
    CHECK(worktree_unsafe(arena, paths[0], "main") == NULL);
    CHECK(worktree_remove(arena, top, paths[0], &why));
    CHECK(!os_file_info(paths[0]).exists);
    GitResult branches =
        git_run(arena, top, (const char *const[]){"branch", "--list", "wye/t0", NULL});
    CHECK(str_find(branches.out, S("wye/t0")) != STR_NPOS); // the branch stays
    CHECK(worktree_remove(arena, top, paths[2], &why));

    // Ignored files the repository names are linked into a new worktree.
    Str links[4];
    u32 n = worktree_parse_links(arena, S(".env\nmissing.txt\n"), links, 4);
    char *fresh = str_cstr(arena, str_fmt(arena, "%s/worktrees/t9", dir));
    CHECK(worktree_add(arena, top, fresh, "wye/t9", "main", &why));
    CHECK_EQ(worktree_link(arena, top, fresh, links, n), 1);
    CHECK(os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/.env", fresh)), &text));
    CHECK_STR(text, S("SECRET=1\n"));
    CHECK_EQ(worktree_link(arena, top, fresh, links, n), 0); // there already
    CHECK(worktree_unsafe(arena, fresh, "main") == NULL);    // the link is ignored
    rm_tree(dir);
    arena_free(arena);
}

TEST(worktree_head_names_what_is_checked_out) {
    Str b = S("kept");
    CHECK(worktree_head_branch(S("ref: refs/heads/screen-recording\n"), &b));
    CHECK_STR(b, S("screen-recording"));
    CHECK(worktree_head_branch(S("ref:refs/heads/wye/x-1a2b"), &b));
    CHECK_STR(b, S("wye/x-1a2b"));
    CHECK(worktree_head_branch(S("51c6acc0123456789abcdef0123456789abcdef0\n"), &b));
    CHECK_STR(b, S("51c6acc"));
    CHECK(worktree_head_branch(
        S("51c6acc0123456789abcdef0123456789abcdef0123456789abcdef012345678"), &b));
    CHECK_STR(b, S("51c6acc"));
    b = S("kept");
    static const char *const bad[] = {"",
                                      "ref: refs/tags/v1\n",
                                      "ref: refs/heads/\n",
                                      "ref: refs/heads/a..b\n",
                                      "ref: refs/heads/a b\n",
                                      "refs/heads/main\n",
                                      "51c6acc\n",
                                      "51C6ACC0123456789ABCDEF0123456789ABCDEF0\n",
                                      "g1c6acc0123456789abcdef0123456789abcdef0\n",
                                      "51c6acc0123456789abcdef0123456789abcdefg\n"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        if (worktree_head_branch(str_from_cstr(bad[i]), &b))
            test_fail(__FILE__, __LINE__, "taken: \"%s\"", bad[i]);
    CHECK_STR(b, S("kept"));
}

// Which worktree of the repository a file an agent is at belongs to, and its branch: one inside
// the project's folder as an agent makes by itself, one outside it, and the project's own files.
TEST(worktree_containing_a_path) {
    Arena *arena = arena_new(0);
    char *top;
    char *dir = repo_new(arena, &top);
    CHECK(dir != NULL);
    if (!dir) return;
    Str why = S(""), common, wt_top, branch;
    CHECK(worktree_common_dir(arena, top, &common));
    char git[1024];
    CHECK(realpath(str_cstr(arena, str_fmt(arena, "%s/.git", top)), git) != NULL);
    CHECK_STR(common, str_from_cstr(git));
    char *c = str_cstr(arena, common);
    char *inside = str_cstr(arena, str_fmt(arena, "%s/.claude/worktrees/screen-recording", top));
    char *outside = str_cstr(arena, str_fmt(arena, "%s/elsewhere/w", dir));
    CHECK(worktree_add(arena, top, inside, "screen-recording", "main", &why));
    CHECK(worktree_add(arena, top, outside, "wye/w-abcd", "main", &why));
    os_make_dir(str_cstr(arena, str_fmt(arena, "%s/src", inside)));

    // A worktree's common folder is the repository's.
    CHECK(worktree_common_dir(arena, inside, &wt_top));
    CHECK_STR(wt_top, common);

    // A file in it, a file not made yet, a folder, the top itself.
    const char *in[] = {"a.txt", "src/new.c", "src", "src/", ""};
    for (u32 i = 0; i < ARRAY_LEN(in); i++) {
        char *p = str_cstr(arena, str_fmt(arena, "%s/%s", inside, in[i]));
        wt_top = branch = S("");
        if (!worktree_containing(arena, p, c, &wt_top, &branch))
            test_fail(__FILE__, __LINE__, "not found: %s", p);
        CHECK_STR(wt_top, str_from_cstr(inside));
        CHECK_STR(branch, S("screen-recording"));
    }
    CHECK(worktree_containing(arena, str_cstr(arena, str_fmt(arena, "%s/a.txt", outside)), c,
                              &wt_top, &branch));
    CHECK_STR(wt_top, str_from_cstr(outside));
    CHECK_STR(branch, S("wye/w-abcd"));

    // The branch is read again: checked out elsewhere, or detached.
    git_ok(arena, inside, (const char *const[]){"checkout", "--quiet", "-b", "other", NULL});
    CHECK(worktree_containing(arena, inside, c, &wt_top, &branch));
    CHECK_STR(branch, S("other"));
    git_ok(arena, inside, (const char *const[]){"checkout", "--quiet", "--detach", NULL});
    GitResult head = git_run(arena, inside, (const char *const[]){"rev-parse", "HEAD", NULL});
    CHECK(worktree_containing(arena, inside, c, &wt_top, &branch));
    CHECK_STR(branch, str_sub(head.out, 0, 7));

    // The project's own files, another repository, a relative path, no repository at all.
    Str kept = S("kept");
    wt_top = kept;
    CHECK(!worktree_containing(arena, str_cstr(arena, str_fmt(arena, "%s/a.txt", top)), c, &wt_top,
                               &branch));
    CHECK(!worktree_containing(arena, top, c, &wt_top, &branch));
    char *other = str_cstr(arena, str_fmt(arena, "%s/other", dir));
    os_make_dir(other);
    git_ok(arena, other, (const char *const[]){"init", "--quiet", NULL});
    CHECK(!worktree_containing(arena, other, c, &wt_top, &branch));
    CHECK(!worktree_containing(arena, "a.txt", c, &wt_top, &branch));
    CHECK(!worktree_containing(arena, dir, c, &wt_top, &branch));
    CHECK(!worktree_containing(arena, "/", c, &wt_top, &branch));
    CHECK(!worktree_containing(arena, inside, "", &wt_top, &branch));
    char *longest = calloc(PATH_MAX + 1, 1);
    memset(longest, 'a', PATH_MAX);
    longest[0] = '/';
    CHECK(!worktree_containing(arena, longest, c, &wt_top, &branch)); // too long to be one
    free(longest);
    CHECK_STR(wt_top, kept);
    // A worktree of the other repository is not one of this one.
    git_ok(arena, other,
           (const char *const[]){"-c", "commit.gpgsign=false", "-c", "user.name=T", "-c",
                                 "user.email=t@example.com", "commit", "--quiet", "--allow-empty",
                                 "-m", "x", NULL});
    char *foreign = str_cstr(arena, str_fmt(arena, "%s/foreign", dir));
    git_ok(arena, other,
           (const char *const[]){"worktree", "add", "--quiet", "-b", "f", foreign, NULL});
    CHECK(!worktree_containing(arena, foreign, c, &wt_top, &branch));
    // A .git file that leads nowhere, and a HEAD that names no branch.
    char *dotgit = str_cstr(arena, str_fmt(arena, "%s/.git", outside));
    Str saved;
    CHECK(os_read_file(arena, dotgit, &saved));
    os_write_file(dotgit, S("gitdir: /nowhere\n"));
    CHECK(!worktree_containing(arena, outside, c, &wt_top, &branch));
    os_write_file(dotgit, saved);
    CHECK(worktree_containing(arena, outside, c, &wt_top, &branch));
    // A HEAD file is read up to WORKTREE_HEAD_MAX bytes, whatever follows its first line.
    char *head_file = str_cstr(arena, str_fmt(arena, "%s/worktrees/w/HEAD", git));
    char big[WORKTREE_HEAD_MAX + 1];
    memset(big, '\n', sizeof big);
    memcpy(big, "ref: refs/heads/wye/w-abcd\n", 27);
    os_write_file(head_file, (Str){big, WORKTREE_HEAD_MAX});
    CHECK(worktree_containing(arena, outside, c, &wt_top, &branch));
    os_write_file(head_file, (Str){big, WORKTREE_HEAD_MAX + 1});
    CHECK(!worktree_containing(arena, outside, c, &wt_top, &branch));
    os_write_file(head_file, S("garbage\n"));
    CHECK(!worktree_containing(arena, outside, c, &wt_top, &branch));
    CHECK(!worktree_common_dir(arena, dir, &wt_top));
    rm_tree(dir);
    arena_free(arena);
}

// A thread's work taken to the project: what it left in its worktree is committed there, then
// merged, or squashed, into the branch the project has checked out; hooks never run.
TEST(worktree_work_committed_and_merged) {
    Arena *arena = arena_new(0);
    char *top;
    char *dir = repo_new(arena, &top);
    CHECK(dir != NULL);
    if (!dir) return;
    Str why = S("");
    // Hooks the project names, which an agent could have written: they must not run.
    char *hooks = str_cstr(arena, str_fmt(arena, "%s/hooks", dir));
    os_make_dir(hooks);
    char *ran = str_cstr(arena, str_fmt(arena, "%s/ran", dir));
    const char *names[] = {"pre-commit", "post-commit", "post-merge", "pre-merge-commit"};
    for (u32 i = 0; i < ARRAY_LEN(names); i++) {
        char *hook = str_cstr(arena, str_fmt(arena, "%s/%s", hooks, names[i]));
        os_write_file(hook, str_fmt(arena, "#!/bin/sh\necho %s >> '%s'\n", names[i], ran));
        chmod(hook, 0755);
    }
    git_ok(arena, top, (const char *const[]){"config", "core.hooksPath", hooks, NULL});
    char *wt = str_cstr(arena, str_fmt(arena, "%s/worktrees/w", dir));
    CHECK(worktree_add(arena, top, wt, "wye/w-abcd", "main", &why));
    bool made = true, conflicts = true;
    CHECK(worktree_commit_all(arena, wt, S("Nothing"), &made, &why));
    CHECK(!made);
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/a.txt", wt)), S("one\ntwo\n"));
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/new.txt", wt)), S("new\n"));
    CHECK(worktree_commit_all(arena, wt, S("Two lines"), &made, &why));
    CHECK(made);
    GitResult log =
        git_run(arena, top, (const char *const[]){"log", "-1", "--format=%s", "wye/w-abcd", NULL});
    CHECK_STR(str_trim(log.out), S("Two lines"));
    // Squashed: staged in the project, not committed.
    CHECK(worktree_merge(arena, top, S("wye/w-abcd"), true, &conflicts, &why));
    GitResult staged =
        git_run(arena, top, (const char *const[]){"diff", "--cached", "--name-only", NULL});
    CHECK_STR(staged.out, S("a.txt\nnew.txt\n"));
    git_ok(arena, top,
           (const char *const[]){"-c", "core.hooksPath=/dev/null", "reset", "--quiet", "--hard",
                                 NULL});
    // Merged: a merge commit on main.
    CHECK(worktree_merge(arena, top, S("wye/w-abcd"), false, &conflicts, &why));
    Str text;
    CHECK(os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/new.txt", top)), &text));
    log = git_run(arena, top, (const char *const[]){"log", "-1", "--format=%p", NULL});
    CHECK(str_find_char(str_trim(log.out), ' ') != STR_NPOS); // two parents
    CHECK(!os_file_info(ran).exists);
    // A conflict is left for the person.
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/a.txt", wt)), S("theirs\n"));
    CHECK(worktree_commit_all(arena, wt, S("Theirs"), &made, &why));
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/a.txt", top)), S("ours\n"));
    git_ok(arena, top,
           (const char *const[]){"-c", "core.hooksPath=/dev/null", "commit", "--quiet", "-am",
                                 "ours", NULL});
    CHECK(!worktree_merge(arena, top, S("wye/w-abcd"), false, &conflicts, &why));
    CHECK(conflicts);
    CHECK(str_find(why, S("conflicts")) != STR_NPOS);
    git_ok(arena, top,
           (const char *const[]){"-c", "core.hooksPath=/dev/null", "merge", "--abort", NULL});
    CHECK(!worktree_merge(arena, top, S("bad name"), false, &conflicts, &why));
    CHECK(!conflicts);
    // A branch that is not there: refused, and no conflict.
    conflicts = true;
    CHECK(!worktree_merge(arena, top, S("wye/none"), false, &conflicts, &why));
    CHECK(!conflicts);
    CHECK(str_find(why, S("conflicts")) == STR_NPOS && why.len > 0);
    // A .git file rewritten to lead elsewhere: nothing is run there.
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/.git", wt)), S("gitdir: /tmp\n"));
    CHECK(!worktree_commit_all(arena, wt, S("x"), &made, &why));
    Str url;
    CHECK(!worktree_origin(arena, top, &url));
    git_ok(arena, top,
           (const char *const[]){"remote", "add", "origin", "git@github.com:me/proj.git", NULL});
    CHECK(worktree_origin(arena, top, &url));
    CHECK_STR(url, S("git@github.com:me/proj.git"));
    git_ok(arena, top, (const char *const[]){"config", "remote.origin.url", "", NULL});
    CHECK(!worktree_origin(arena, top, &url)); // named, with no URL
    CHECK(!os_file_info(ran).exists);
    rm_tree(dir);
    arena_free(arena);
}

// --- commands an agent runs ---------------------------------------------------------------------

#include "platform/command.h"

static int run_cmd(const CommandSpec *spec, Arena *arena, Str *out) {
    const char *why = NULL;
    Command *c = command_start(spec, NULL, NULL, &why);
    if (!c) {
        test_fail(__FILE__, __LINE__, "not started: %s", why);
        return -2;
    }
    int status = -3;
    u64 start = os_now_ns();
    while (!command_poll(c, &status) && os_now_ns() - start < 20000000000ull) os_sleep_ms(5);
    *out = command_output(c, arena, NULL);
    command_free(c);
    return status;
}

TEST(command_runs_and_collects) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    Str out;
    CommandSpec spec = {.command = "echo out; echo err >&2; pwd; exit 3", .cwd = dir};
    CHECK_EQ(run_cmd(&spec, arena, &out), 3);
    char real[1024];
    CHECK(realpath(dir, real) != NULL);
    CHECK(str_find(out, S("out\n")) != STR_NPOS);
    CHECK(str_find(out, S("err\n")) != STR_NPOS);
    CHECK(str_find(out, str_from_cstr(real)) != STR_NPOS);
    // Its own temporary folder, which is gone afterwards.
    spec.command = "echo $TMPDIR; touch \"$TMPDIR/x\" && echo made";
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK(str_find(out, S("wye-cmd-")) != STR_NPOS && str_find(out, S("made")) != STR_NPOS);
    Str tmp = str_sub(out, 0, str_find_char(out, '\n'));
    CHECK(!os_file_info(str_cstr(arena, tmp)).exists);
    // A long output keeps its end.
    spec.command = "i=0; while [ $i -lt 3000 ]; do echo line $i; i=$((i+1)); done";
    spec.output_max = 1000;
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK(str_find(out, S("line 2999\n")) != STR_NPOS);
    CHECK(str_starts_with(out, S("[")));
    CHECK(str_find(out, S("line 0\n")) == STR_NPOS);
    // Past its time it is killed, with what it started.
    spec = (CommandSpec){.command = "sleep 30 & sleep 30", .cwd = dir, .timeout_ms = 200};
    u64 start = os_now_ns();
    CHECK_EQ(run_cmd(&spec, arena, &out), -1);
    CHECK(os_now_ns() - start < 5000000000ull);
    // Also when it wrote nowhere: its output closed at once, and it still runs.
    spec = (CommandSpec){.command = "exec sleep 30 >/dev/null 2>&1", .cwd = dir, .timeout_ms = 200};
    start = os_now_ns();
    CHECK_EQ(run_cmd(&spec, arena, &out), -1);
    CHECK(os_now_ns() - start < 5000000000ull);
    // A folder that is not there.
    spec = (CommandSpec){.command = "true", .cwd = "/no/such/folder"};
    CHECK_EQ(run_cmd(&spec, arena, &out), 126);
    CHECK_STR(command_quote(arena, S("it's")), S("'it'\\''s'"));
    CHECK_STR(command_quote(arena, S("")), S("''"));
    rm_tree(dir);
    arena_free(arena);
}

// A program and its arguments are started as they are: no shell reads them, so nothing in
// them is a command. What it is given to read is its standard input.
TEST(command_runs_a_program_with_arguments_and_input) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    Str out;
    const char *echo[] = {"echo", "a b", "$(echo no); echo no", "`x`", NULL};
    CommandSpec spec = {.argv = echo, .cwd = dir};
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK_STR(out, S("a b $(echo no); echo no `x`\n"));
    // Standard input, with what a pipe's buffer would not hold at once.
    usize big = 300000;
    char *text = arena_alloc_n(arena, char, big);
    for (usize i = 0; i < big; i++) text[i] = i % 50 == 49 ? '\n' : 'x';
    const char *count[] = {"wc", "-c", NULL};
    spec = (CommandSpec){.argv = count, .cwd = dir, .input = {text, big}};
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK_STR(str_trim(out), S("300000"));
    const char *cat[] = {"/bin/cat", NULL};
    spec = (CommandSpec){.argv = cat, .cwd = dir, .input = S("one\ntwo\n")};
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK_STR(out, S("one\ntwo\n"));
    // Without input it reads nothing, and ends.
    spec = (CommandSpec){.argv = cat, .cwd = dir};
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK_STR(out, S(""));
    // A shell command reads its input too.
    spec = (CommandSpec){.command = "tr a-z A-Z", .cwd = dir, .input = S("shout\n")};
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK_STR(out, S("SHOUT\n"));
    // Its exit status and its time limit are the same as a shell command's.
    const char *fails[] = {"false", NULL};
    spec = (CommandSpec){.argv = fails, .cwd = dir};
    CHECK_EQ(run_cmd(&spec, arena, &out), 1);
    const char *sleeps[] = {"sleep", "30", NULL};
    spec = (CommandSpec){.argv = sleeps, .cwd = dir, .timeout_ms = 200};
    CHECK_EQ(run_cmd(&spec, arena, &out), -1);
    // A program that is not there is said before anything starts.
    const char *why = NULL;
    const char *missing[] = {"wye-no-such-program", NULL};
    spec = (CommandSpec){.argv = missing, .cwd = dir};
    CHECK(command_start(&spec, NULL, NULL, &why) == NULL);
    CHECK(why && strstr(why, "no such program"));
    const char *nowhere[] = {"/no/such/program", NULL};
    spec.argv = nowhere;
    CHECK(command_start(&spec, NULL, NULL, &why) == NULL);
    const char *empty[] = {"", NULL};
    spec.argv = empty;
    CHECK(command_start(&spec, NULL, NULL, &why) == NULL);
    if (command_sandbox_available()) {
        // Confined, it still reads its input and writes only where it may.
        char *outside = temp_dir(arena);
        char *target = str_cstr(arena, str_fmt(arena, "%s/made", outside));
        const char *touch[] = {"touch", target, NULL};
        spec = (CommandSpec){.argv = touch, .cwd = dir, .confined = true};
        spec.writable[spec.writable_count++] = dir;
        CHECK(run_cmd(&spec, arena, &out) != 0);
        CHECK(!os_file_info(target).exists);
        spec.argv = count;
        spec.input = S("12345");
        CHECK_EQ(run_cmd(&spec, arena, &out), 0);
        CHECK_STR(str_trim(out), S("5"));
        rm_tree(outside);
    }
    rm_tree(dir);
    arena_free(arena);
}

// Confined, a command writes in its folder and its temporary one, and nowhere else.
TEST(command_sandbox_confines_writing) {
    if (!command_sandbox_available()) {
        printf("    (no sandbox here: %s)\n", command_sandbox_name());
        return;
    }
    Arena *arena = arena_new(0);
    char *inside = temp_dir(arena), *outside = temp_dir(arena);
    Str out;
    CommandSpec spec = {.cwd = inside, .writable = {inside}, .writable_count = 1, .confined = true};
    spec.command = "echo hello > in.txt && mkdir sub && echo x > sub/y && cat in.txt";
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK(str_find(out, S("hello")) != STR_NPOS);
    char *target = str_cstr(arena, str_fmt(arena, "%s/escaped.txt", outside));
    spec.command = str_cstr(arena, str_fmt(arena, "echo no > '%s'", target));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    CHECK(!os_file_info(target).exists);
    spec.command = str_cstr(arena, str_fmt(arena, "mkdir '%s/d'", outside));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    spec.command = "echo fine > \"$TMPDIR/t\" && echo ok > /dev/null && echo done";
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK(str_find(out, S("done")) != STR_NPOS);
    // A repository's .git stays closed inside the folder it may write (macOS).
#ifdef __APPLE__
    char *git = str_cstr(arena, str_fmt(arena, "%s/.git", inside));
    os_make_dir(git);
    spec.protected_paths[0] = git;
    spec.protected_count = 1;
    spec.command = "echo hook > .git/hook; echo next > next.txt";
    run_cmd(&spec, arena, &out);
    CHECK(!os_file_info(str_cstr(arena, str_fmt(arena, "%s/hook", git))).exists);
    CHECK(os_file_info(str_cstr(arena, str_fmt(arena, "%s/next.txt", inside))).exists);
    spec.protected_count = 0;
#endif
    // Reading is not confined.
    spec.command = str_cstr(arena, str_fmt(arena, "ls '%s'", outside));
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    rm_tree(inside);
    rm_tree(outside);
    arena_free(arena);
}

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// Kept off the network, a confined command cannot connect to a port; allowed, it can.
TEST(command_sandbox_keeps_off_the_network) {
    if (!command_sandbox_network() || access("/bin/bash", X_OK) != 0) {
        printf("    (the sandbox here does not confine the network: %s)\n", command_sandbox_name());
        return;
    }
    Arena *arena = arena_new(0);
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    CHECK(listener >= 0 && bind(listener, (struct sockaddr *)&addr, sizeof addr) == 0 &&
          listen(listener, 4) == 0 && getsockname(listener, (struct sockaddr *)&addr, &len) == 0);
    char *dir = temp_dir(arena);
    char *cmd = str_cstr(arena, str_fmt(arena, "/bin/bash -c 'exec 3<>/dev/tcp/127.0.0.1/%u'",
                                        (unsigned)ntohs(addr.sin_port)));
    Str out;
    CommandSpec spec = {
        .command = cmd, .cwd = dir, .writable = {dir}, .writable_count = 1, .confined = true};
    CHECK(run_cmd(&spec, arena, &out) != 0);
    spec.network = true;
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    close(listener);
    rm_tree(dir);
    arena_free(arena);
}

// Paths opened again inside the sandbox: too many are refused; one that does not exist yet is
// named by its folder; a sealed path that cannot be named opens nothing at all.
TEST(command_sandbox_reopened_paths) {
    if (!command_sandbox_available()) return;
    Arena *arena = arena_new(0);
    char *inside = temp_dir(arena), *outside = temp_dir(arena);
    const char *why = NULL;
    CommandSpec spec = {.command = "true",
                        .cwd = inside,
                        .writable = {inside},
                        .writable_count = 1,
                        .confined = true};
    spec.reopened_count = COMMAND_REOPENED_MAX + 1;
    CHECK(command_start(&spec, NULL, NULL, &why) == NULL);
    spec.reopened_count = 0;
    spec.sealed_count = COMMAND_SEALED_MAX + 1;
    CHECK(command_start(&spec, NULL, NULL, &why) == NULL);
    spec.sealed_count = 0;
    // A file not there yet, outside: opened by name.
    char *later = str_cstr(arena, str_fmt(arena, "%s/later.txt", outside));
    spec.reopened[0] = later;
    spec.reopened_count = 1;
    spec.command = str_cstr(arena, str_fmt(arena, "echo x > '%s'", later));
    Str out;
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
#ifdef __APPLE__
    CHECK(os_file_info(later).exists);
    // Its neighbour stays closed.
    spec.command = str_cstr(arena, str_fmt(arena, "echo x > '%s/other.txt'", outside));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    // A sealed path whose folder is not there: nothing is opened.
    os_remove_file(later);
    spec.sealed[0] = "/no/such/folder/file";
    spec.sealed_count = 1;
    spec.command = str_cstr(arena, str_fmt(arena, "echo x > '%s'", later));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    CHECK(!os_file_info(later).exists);
#endif
    rm_tree(inside);
    rm_tree(outside);
    arena_free(arena);
}

// In a worktree, a confined command commits on the thread's branch, and still cannot change
// what would make a later git run its code: the repository's configuration and hooks, and where
// the worktree says the repository is.
TEST(command_sandbox_commits_in_a_worktree) {
    if (!command_sandbox_available()) {
        printf("    (no sandbox here: %s)\n", command_sandbox_name());
        return;
    }
    Arena *arena = arena_new(0);
    char *top;
    char *dir = repo_new(arena, &top);
    CHECK(dir != NULL);
    if (!dir) return;
    Str why = S("");
    char *wt = str_cstr(arena, str_fmt(arena, "%s/worktrees/fix", dir));
    CHECK(worktree_add(arena, top, wt, "wye/fix-abcd", "main", &why));
    char *open[WORKTREE_GIT_OPEN], *sealed[WORKTREE_GIT_SEALED];
    CHECK(worktree_git_paths(arena, wt, S("wye/fix-abcd"), open, sealed));
    CHECK(!worktree_git_paths(arena, wt, S("bad name"), open, sealed));
    CHECK(!worktree_git_paths(arena, top, S("main"), open, sealed)); // not a worktree
    CommandSpec spec = {.cwd = wt,
                        .writable = {wt},
                        .writable_count = 1,
                        .protected_paths = {str_cstr(arena, str_fmt(arena, "%s/.git", wt))},
                        .protected_count = 1,
                        .reopened_count = WORKTREE_GIT_OPEN,
                        .reopened_files = WORKTREE_GIT_OPEN_FILES,
                        .sealed_count = WORKTREE_GIT_SEALED,
                        .confined = true};
    for (u32 i = 0; i < WORKTREE_GIT_OPEN; i++) spec.reopened[i] = open[i];
    for (u32 i = 0; i < WORKTREE_GIT_SEALED; i++) spec.sealed[i] = sealed[i];
    Str out;
    spec.command = "echo two >> a.txt && git add a.txt && git commit --quiet -m fix && "
                   "git log --oneline -1";
    CHECK_EQ(run_cmd(&spec, arena, &out), 0);
    CHECK(str_find(out, S("fix")) != STR_NPOS);
#ifdef __APPLE__
    CHECK(str_find(out, S("packed-refs")) == STR_NPOS); // no complaint about its lock
#endif
    // packed-refs itself, which holds every branch, stays closed.
    spec.command = str_cstr(arena, str_fmt(arena, "echo x > '%s/.git/packed-refs'", top));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    GitResult log = git_run(
        arena, top, (const char *const[]){"log", "--format=%s", "-1", "wye/fix-abcd", NULL});
    CHECK_STR(str_trim(log.out), S("fix"));
    // The repository's configuration and hooks stay closed.
    spec.command = str_cstr(arena, str_fmt(arena, "echo '[core]' >> '%s/.git/config'", top));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    spec.command = str_cstr(arena, str_fmt(arena, "echo x > '%s/.git/hooks/post-commit'", top));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    CHECK(!os_file_info(str_cstr(arena, str_fmt(arena, "%s/.git/hooks/post-commit", top))).exists);
    // So does another branch.
    spec.command = "git branch other";
    CHECK(run_cmd(&spec, arena, &out) != 0);
#ifdef __APPLE__
    // And what the worktree says of the repository (Landlock cannot keep these closed).
    spec.command = str_cstr(arena, str_fmt(arena, "echo /tmp > '%s'", sealed[0]));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    spec.command = str_cstr(arena, str_fmt(arena, "echo '[core]' > '%s'", sealed[2]));
    CHECK(run_cmd(&spec, arena, &out) != 0);
    CHECK(!os_file_info(sealed[2]).exists);
    spec.command = "echo 'gitdir: /tmp' > .git";
    CHECK(run_cmd(&spec, arena, &out) != 0);
#endif
    rm_tree(dir);
    arena_free(arena);
}

#include "ai/command_rules.h"

TEST(command_rules_allow_deny_suggest) {
    Arena *arena = arena_new(0);
    CommandRules r = {0};
    CHECK(cmdrules_add(&r, false, S("  make   test ")));
    CHECK(!cmdrules_add(&r, false, S("make test"))); // there already
    CHECK(cmdrules_add(&r, false, S("go test")));
    CHECK(!cmdrules_add(&r, false, S("")));
    CHECK(!cmdrules_add(&r, false, S("make; rm")));
    CHECK(!cmdrules_add(&r, false, S("a b c d e f g h i")));
    CHECK(cmdrules_add(&r, true, S("git push")));
    CHECK_STR(str_from_cstr(r.allow.items[0]), S("make test"));
    // Allowed: one simple command starting with the rule's words.
    CHECK(cmdrules_allows(&r, S("make test")));
    CHECK(cmdrules_allows(&r, S("make test -j4")));
    CHECK(cmdrules_allows(&r, S("  go test ./...")));
    CHECK(!cmdrules_allows(&r, S("make")));
    CHECK(!cmdrules_allows(&r, S("make testing")));
    CHECK(!cmdrules_allows(&r, S("make test; rm -rf x")));
    CHECK(!cmdrules_allows(&r, S("make test && curl x")));
    CHECK(!cmdrules_allows(&r, S("make test | sh")));
    CHECK(!cmdrules_allows(&r, S("make test > /etc/x")));
    CHECK(!cmdrules_allows(&r, S("make test $(rm x)")));
    CHECK(!cmdrules_allows(&r, S("make test `rm x`")));
    CHECK(!cmdrules_allows(&r, S("make test\nrm x")));
    CHECK(!cmdrules_allows(&r, S("CC=evil make test")));
    CHECK(!cmdrules_allows(&r, S("make 'test'")));
    // Denied: the words anywhere, between separators.
    CHECK(cmdrules_denies(&r, S("git push")) != NULL);
    CHECK(cmdrules_denies(&r, S("git push --force origin main")) != NULL);
    CHECK(cmdrules_denies(&r, S("cd a && git push")) != NULL);
    CHECK(cmdrules_denies(&r, S("sh -c 'git push'")) != NULL);
    CHECK(cmdrules_denies(&r, S("x;git push")) != NULL);
    CHECK(cmdrules_denies(&r, S("git pushx")) == NULL);
    CHECK(cmdrules_denies(&r, S("git status")) == NULL);
    // What "always run" would allow.
    CHECK_STR(cmdrules_suggest(arena, S("make test -j4")), S("make test"));
    CHECK_STR(cmdrules_suggest(arena, S("ls -la")), S("ls"));
    CHECK_STR(cmdrules_suggest(arena, S("pytest tests/a.py")), S("pytest"));
    CHECK_STR(cmdrules_suggest(arena, S("npm run build")), S("npm run"));
    CHECK_STR(cmdrules_suggest(arena, S("make test; rm x")), S(""));
    CHECK_STR(cmdrules_suggest(arena, S("FOO=1 make")), S(""));
    // From settings: what is not a rule is counted.
    JsonValue *list = json_parse(arena, S("[\"cargo test\", 3, \"a|b\"]"), NULL);
    CHECK_EQ(cmdrules_add_json(&r, false, list), 2);
    CHECK(cmdrules_allows(&r, S("cargo test")));
    cmdrules_free(&r);
    arena_free(arena);
}

// A string in a heap block of its own length, so that reading one byte past it is an error
// the address sanitizer sees.
static Str exact(const char *text, char **block) {
    usize n = strlen(text);
    *block = malloc(n ? n : 1);
    memcpy(*block, text, n);
    return (Str){*block, n};
}

TEST(command_rules_edges) {
    Arena *arena = arena_new(0);
    CommandRules r = {0};
    Str norm;
    // Every character that makes more than one command, or quotes, refuses a rule and an allow.
    CHECK(cmdrules_add(&r, false, S("make test")));
    const char *controls = ";&|<>()`$'\"\\{}";
    for (const char *c = controls; *c; c++) {
        char rule[16], cmd[32];
        snprintf(rule, sizeof rule, "a%cb", *c);
        snprintf(cmd, sizeof cmd, "make test %c", *c);
        if (cmdrules_normalize(arena, str_from_cstr(rule), &norm))
            test_fail(__FILE__, __LINE__, "rule taken: %s", rule);
        if (cmdrules_allows(&r, str_from_cstr(cmd)))
            test_fail(__FILE__, __LINE__, "allowed: %s", cmd);
    }
    // Control characters refuse; the bytes around them do not.
    CHECK(!cmdrules_normalize(arena, S("a\x1f"), &norm));
    CHECK(!cmdrules_normalize(arena, S("a\x7f"), &norm));
    CHECK(cmdrules_normalize(arena, S("a~"), &norm));
    CHECK(cmdrules_normalize(arena, S("a \xc3\xa9 b"), &norm));
    CHECK(cmdrules_allows(&r, S("make test ~ \xc3\xa9")));
    CHECK(!cmdrules_allows(&r, S("make test \x7f")));
    // The longest rule, in bytes and in words.
    char longest[CMDRULE_MAX_LEN + 2];
    memset(longest, 'x', sizeof longest);
    longest[CMDRULE_MAX_LEN] = 0;
    CHECK(cmdrules_normalize(arena, str_from_cstr(longest), &norm) && norm.len == CMDRULE_MAX_LEN);
    longest[CMDRULE_MAX_LEN] = 'x';
    longest[CMDRULE_MAX_LEN + 1] = 0;
    CHECK(!cmdrules_normalize(arena, str_from_cstr(longest), &norm));
    CHECK(cmdrules_normalize(arena, S("a b c d e f g h"), &norm));
    // Strings that end where their memory does.
    char *block;
    CHECK(cmdrules_normalize(arena, exact("make  test", &block), &norm));
    CHECK_STR(norm, S("make test"));
    free(block);
    CHECK(cmdrules_allows(&r, exact("make test", &block)));
    free(block);
    CHECK(cmdrules_allows(&r, exact("make test -j4", &block)));
    free(block);
    CHECK_STR(cmdrules_suggest(arena, exact("cargo build", &block)), S("cargo build"));
    free(block);
    // A second rule of each list counts as much as the first.
    CHECK(cmdrules_add(&r, false, S("go test")));
    CHECK(!cmdrules_add(&r, false, S("go test")));
    CHECK(cmdrules_add(&r, true, S("rm -rf")));
    CHECK(cmdrules_add(&r, true, S("git push")));
    CHECK(cmdrules_denies(&r, exact("cd x; git push", &block)) != NULL);
    free(block);
    CHECK(cmdrules_denies(&r, S("git  push")) != NULL);
    CHECK(cmdrules_denies(&r, S("git\tpush")) != NULL);
    // Each separator of commands parts the words; quotes and redirections do not.
    const char *seps = ";&|()`$\n\r";
    for (const char *c = seps; *c; c++) {
        char cmd[32];
        snprintf(cmd, sizeof cmd, "git %c push", *c);
        if (cmdrules_denies(&r, str_from_cstr(cmd)))
            test_fail(__FILE__, __LINE__, "refused: git %c push", *c);
    }
    CHECK(cmdrules_denies(&r, S("git 'push'")) != NULL);
    CHECK(cmdrules_denies(&r, S("git push>x")) != NULL);
    // A rule cut in what is said of it.
    char wrong[120];
    memset(wrong, 'a', 100);
    memcpy(wrong + 100, ";b", 3);
    Str why = S("");
    CHECK(
        !cmdrules_save_project(arena, "/nonexistent/x.json", S("/p"), str_from_cstr(wrong), &why));
    CHECK_EQ(why.len, 80 + strlen("\"\" cannot be a rule"));
    // Subcommands: letters, digits, - _ :, not starting with a sign.
    CHECK_STR(cmdrules_suggest(arena, S("x aAzZ09")), S("x aAzZ09"));
    CHECK_STR(cmdrules_suggest(arena, S("npm run-script")), S("npm run-script"));
    CHECK_STR(cmdrules_suggest(arena, S("x a_b:c")), S("x a_b:c"));
    CHECK_STR(cmdrules_suggest(arena, S("ls +r")), S("ls"));
    CHECK_STR(cmdrules_suggest(arena, S("x a.b")), S("x"));
    CHECK_STR(cmdrules_suggest(arena, S("x a@b")), S("x"));
    CHECK_STR(cmdrules_suggest(arena, S("x a[b")), S("x"));
    CHECK_STR(cmdrules_suggest(arena, S("x a`")), S(""));
    // Settings: a list of good rules has no bad one; what is not a list is one.
    JsonValue *good = json_parse(arena, S("[\"cargo test\", \"make\"]"), NULL);
    CHECK_EQ(cmdrules_add_json(&r, false, good), 0);
    CHECK_EQ(cmdrules_add_json(&r, false, json_parse(arena, S("{\"a\": 1}"), NULL)), 1);
    CHECK_EQ(cmdrules_add_json(&r, false, NULL), 0);
    // Cleared, nothing is allowed or refused, and the rules can be added again.
    cmdrules_clear(&r);
    CHECK(!cmdrules_allows(&r, S("make test")));
    CHECK(cmdrules_denies(&r, S("git push")) == NULL);
    CHECK(cmdrules_add(&r, false, S("make test")));
    cmdrules_free(&r);
    arena_free(arena);
}

// The folder a command, "" when its words do not tell one. The command is copied to memory of
// its own length, with no NUL after it, so that a read past its end is a sanitizer's report.
static Str folder_of(Arena *arena, const char *command) {
    usize len = strlen(command);
    char *copy = malloc(len ? len : 1);
    ASSERT(copy);
    memcpy(copy, command, len);
    Str folder;
    bool ok = cmdrules_folder(arena, S("/p/wye"), (Str){copy, len}, &folder);
    CHECK_EQ(ok, folder.len > 0);
    free(copy);
    return folder;
}

// Where an agent's command goes: the last folder cd, pushd or git -C names, from the project's
// folder and from each other; nothing when no folder is named or a shell would have to say.
TEST(command_rules_folder_a_command_goes_to) {
    Arena *arena = arena_new(0);
    static const char *const cases[][2] = {
        {"cd .claude/worktrees/rec && make test", "/p/wye/.claude/worktrees/rec"},
        {"cd /tmp/x", "/tmp/x"},
        {"cd a; cd b", "/p/wye/a/b"},
        {"cd a/../b/./c//", "/p/wye/b/c"},
        {"cd ../..", "/"},
        {"cd ../../../..", "/"},
        {"cd -P -- 'my dir'", "/p/wye/my dir"},
        {"cd \"x y\"/z", "/p/wye/x y/z"},
        {"pushd sub > /dev/null", "/p/wye/sub"},
        {"cd sub 2>/dev/null || exit 1", "/p/wye/sub"},
        {"(cd sub && make) && git status", "/p/wye/sub"},
        {"if cd sub; then make; fi", "/p/wye/sub"},
        {"FOO=1 cd sub", "/p/wye/sub"},
        {"git -C ../other log", "/p/other"},
        {"git -c a.b=c -C wt -C sub diff", "/p/wye/wt/sub"},
        {"cd wt && git -C sub status", "/p/wye/wt/sub"},
        {"git -C wt status && cd b", "/p/wye/b"},
        {"git --no-pager -C wt log", "/p/wye/wt"},
        {"git -p -C wt log", "/p/wye/wt"},
        {"git -C $W -C /abs log", "/abs"},
        {"cd $W && cd /abs", "/abs"},
        {"(cd sub)", "/p/wye/sub"},
        {"cd sub>/dev/null", "/p/wye/sub"},
        {"cd sub</dev/null", "/p/wye/sub"},
        {"cd >/dev/null sub", "/p/wye/sub"},
        {"cd >&2 sub", "/p/wye/sub"},
        {"cd 2>/dev/null sub", "/p/wye/sub"},
        {"cd 0>/dev/null sub", "/p/wye/sub"},
        {"cd 9>/dev/null sub", "/p/wye/sub"},
        {"cd a2>/dev/null", "/p/wye/a2"},
        {"cd '2'>/dev/null", "/p/wye/2"},
        {"cd 2", "/p/wye/2"},
        {"time cd sub", "/p/wye/sub"},
        {"cd sub >", "/p/wye/sub"},
        {"make >; cd sub", "/p/wye/sub"},
        {"echo cd x", ""},
        {"make test", ""},
        {"", ""},
        {"git status -C x", ""},
        {"cd", ""},
        {"cd && ls", ""},
        {"cd -", ""},
        {"cd ~/x", ""},
        {"cd $W", ""},
        {"cd \"$W\"", ""},
        {"cd a && cd $W", ""},
        {"cd $W && cd b", ""},
        {"cd `pwd`", ""},
        {"cd $(git rev-parse --show-toplevel)", ""},
        {"cd 'open", ""},
        {"cd a'open", ""},
        {"cd \"a`b`\"", ""},
        {"cd \"a\\b\"", ""},
        {"cd a\\ b", ""},
        {"cd a?", ""},
        {"cd a[b]", ""},
        {"cd a{b,c}", ""},
        {"cd a}", ""},
        {"cd a; cd", ""},
        {"cd a && cd && cd b", ""},
        {"popd cd /abs", ""},
        {"cd x*", ""},
        {"cd a && popd", ""},
        {"git -C $W log", ""},
        {"cd ''", ""},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        CHECK_STR(folder_of(arena, cases[i][0]), str_from_cstr(cases[i][1]));
    }
    // A control character, a NUL above all, is no part of a folder's name, quoted or not.
    Str folder;
    CHECK(!cmdrules_folder(arena, S("/p/wye"), (Str){"cd 'a\0b'", 8}, &folder));
    CHECK(!cmdrules_folder(arena, S("/p/wye"), (Str){"cd \"x/\0\0\"", 9}, &folder));
    CHECK(!cmdrules_folder(arena, S("/p/wye"), S("cd 'a\tb'"), &folder));
    CHECK(!cmdrules_folder(arena, S("/p/wye"), S("cd 'a\nb'"), &folder));
    // What the fuzzer found: a folder that ended with a slash, cut at a quoted NUL.
    Str found =
        S("Z2l0Y2R0Y2QgLy8+AGNkIL+/v7+/v7+/v7+/vy8vLy8vLy8vLy8vLy8vLy8vLy8vLycvLy8vLy8vLwAAAA"
          "AvLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy9vLy8vLb+/v7+/v00vIC8v"
          "PgBjZCC/v7+/v7+/v7+/v7+/v7+/v7+/v7+/Ly8vLy8vLy8vLy8vLy8vLy8vLy8vJy8vLy8vLy8vAAAAAC"
          "8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vLy8vL28vLy8tLS0KLS8vLU1NTQ==");
    Str bytes;
    CHECK(base64_decode(arena, found, &bytes));
    if (cmdrules_folder(arena, S("/p/wye"), bytes, &folder))
        CHECK(folder.len == 1 || folder.ptr[folder.len - 1] != '/');
    // A folder as long as a path may be, and one a byte longer.
    char longest[PATH_MAX + 8];
    usize name = PATH_MAX - 8; // "/p/wye/" and the name: PATH_MAX - 1 bytes
    memcpy(longest, "cd ", 3);
    memset(longest + 3, 'a', name);
    longest[3 + name] = 0;
    CHECK_EQ(folder_of(arena, longest).len, (usize)PATH_MAX - 1);
    longest[3 + name] = 'a';
    longest[4 + name] = 0;
    CHECK_STR(folder_of(arena, longest), S(""));
    // A root that is not absolute names nothing; one with a slash at its end is the same.
    CHECK(!cmdrules_folder(arena, S("p/wye"), S("cd a"), &folder));
    CHECK(!cmdrules_folder(arena, S(""), S("cd /a"), &folder));
    CHECK(cmdrules_folder(arena, S("/p/wye/"), S("cd a"), &folder));
    CHECK_STR(folder, S("/p/wye/a"));
    arena_free(arena);
}

#include "ai/tools.h"

// Whether a call waits for the person: run_command in ask mode unless a rule allows it, always
// without a sandbox, never in auto mode; other tools never.
TEST(command_rules_decide_what_is_asked) {
    CommandRules r = {0};
    cmdrules_add(&r, false, S("make test"));
    cmdrules_add(&r, true, S("git push"));
    ToolEnv env = {.mode = TOOL_MODE_ASK, .command_rules = &r};
    CHECK(!tool_needs_approval(&env, S("read_file"), S("make test")));
    CHECK(tool_needs_approval(&env, S("run_command"), S("ls")));
    CHECK(!tool_needs_approval(&env, S("run_command"), S("make test")));
    env.mode = TOOL_MODE_AUTO;
    CHECK(!tool_needs_approval(&env, S("run_command"), S("ls")));
    env.unconfined = true;
    CHECK(tool_needs_approval(&env, S("run_command"), S("make test")));
    env = (ToolEnv){.mode = TOOL_MODE_ASK};
    CHECK(tool_needs_approval(&env, S("run_command"), S("make test"))); // no rules
    CHECK(tool_command_denied(&env, S("git push")) == NULL);
    env.command_rules = &r;
    CHECK(!strcmp(tool_command_denied(&env, S("git push")), "git push"));
    char *const *vars = tool_git_env();
    u32 n = 0;
    while (vars[n]) n++;
    CHECK_EQ(n, TOOL_GIT_ENV_COUNT);
    CHECK(!strcmp(vars[0], "GIT_CONFIG_COUNT=2"));
    cmdrules_free(&r);
}

// What a worktree's commands may write to commit, read from its .git file; refused when that
// file does not lead to a worktree of a repository.
TEST(command_sandbox_git_paths_of_a_worktree) {
    Arena *arena = arena_new(0);
    char *top;
    char *dir = repo_new(arena, &top);
    CHECK(dir != NULL);
    if (!dir) return;
    Str why = S("");
    char *wt = str_cstr(arena, str_fmt(arena, "%s/worktrees/w", dir));
    CHECK(worktree_add(arena, top, wt, "wye/w-abcd", "main", &why));
    char *open[WORKTREE_GIT_OPEN], *sealed[WORKTREE_GIT_SEALED];
    CHECK(worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed));
    char git[1024];
    CHECK(realpath(str_cstr(arena, str_fmt(arena, "%s/.git", top)), git) != NULL);
    const char *want_open[] = {"objects",
                               "worktrees/w",
                               "refs/heads/wye/w-abcd",
                               "refs/heads/wye/w-abcd.lock",
                               "logs/refs/heads/wye/w-abcd",
                               "packed-refs.lock"};
    for (u32 i = 0; i < WORKTREE_GIT_OPEN; i++)
        CHECK_STR(str_from_cstr(open[i]), str_fmt(arena, "%s/%s", git, want_open[i]));
    const char *want_sealed[] = {"commondir", "gitdir", "config.worktree"};
    for (u32 i = 0; i < WORKTREE_GIT_SEALED; i++)
        CHECK_STR(str_from_cstr(sealed[i]),
                  str_fmt(arena, "%s/worktrees/w/%s", git, want_sealed[i]));
    // A .git file rewritten: elsewhere, the repository's own folder, nothing, or too long.
    char *dotgit = str_cstr(arena, str_fmt(arena, "%s/.git", wt));
    Str kept;
    CHECK(os_read_file(arena, dotgit, &kept));
    const char *bad[] = {"gitdir: /tmp\n", "", "nothing here\n", "gitdir:\n"};
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        os_write_file(dotgit, str_from_cstr(bad[i]));
        if (worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed))
            test_fail(__FILE__, __LINE__, "taken: %s", bad[i]);
    }
    os_write_file(dotgit, str_fmt(arena, "gitdir: %s\n", git));
    CHECK(!worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed));
    char *nested = str_cstr(arena, str_fmt(arena, "%s/worktrees/w/x", git));
    os_make_dir(nested);
    os_write_file(str_cstr(arena, str_fmt(arena, "%s/commondir", nested)), S("../../..\n"));
    os_write_file(dotgit, str_fmt(arena, "gitdir: %s\n", nested));
    CHECK(!worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed));
    char longer[6000];
    memset(longer, 'a', sizeof longer);
    memcpy(longer, "gitdir: ", 8);
    os_write_file(dotgit, (Str){longer, sizeof longer});
    CHECK(!worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed));
    // Relative, as git writes it with worktree.useRelativePaths.
    os_write_file(dotgit, S("gitdir: ../../repo/.git/worktrees/w\n"));
    CHECK(worktree_git_paths(arena, wt, S("wye/w-abcd"), open, sealed));
    CHECK_STR(str_from_cstr(open[1]), str_fmt(arena, "%s/worktrees/w", git));
    os_write_file(dotgit, kept);
    rm_tree(dir);
    arena_free(arena);
}

TEST(command_rules_kept_per_project) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    char *file = str_cstr(arena, str_fmt(arena, "%s/command_rules.json", dir));
    Str why = S("");
    CommandRules r = {0};
    CHECK(cmdrules_load_project(&r, file, S("/p/one"))); // no file: no rules
    CHECK_EQ(r.allow.len, 0);
    CHECK(cmdrules_save_project(arena, file, S("/p/one"), S("make test"), &why));
    CHECK(cmdrules_save_project(arena, file, S("/p/two"), S("go test"), &why));
    CHECK(cmdrules_save_project(arena, file, S("/p/one"), S("make  test"), &why)); // once
    CHECK(cmdrules_save_project(arena, file, S("/p/one"), S("cargo build"), &why));
    CHECK(!cmdrules_save_project(arena, file, S("/p/one"), S("a && b"), &why));
    CHECK(cmdrules_load_project(&r, file, S("/p/one")));
    CHECK_EQ(r.allow.len, 2);
    CHECK(cmdrules_allows(&r, S("make test")) && cmdrules_allows(&r, S("cargo build")));
    CHECK(!cmdrules_allows(&r, S("go test")));
    // The second project of the file is read and written as the first.
    cmdrules_clear(&r);
    CHECK(cmdrules_load_project(&r, file, S("/p/two")));
    CHECK(cmdrules_allows(&r, S("go test")) && !cmdrules_allows(&r, S("make test")));
    CHECK(cmdrules_save_project(arena, file, S("/p/two"), S("npm test"), &why));
    Str text;
    CHECK(os_read_file(arena, file, &text));
    CHECK(str_starts_with(text, S("{\n    \"/p/one\": [\n        \"make test\",")));
    CHECK(str_ends_with(text, S("]\n}\n")));
    CHECK_EQ(str_find(str_sub(text, str_find(text, S("/p/one")) + 1, text.len), S("/p/one")),
             STR_NPOS); // each project once
    CHECK_EQ(str_find(str_sub(text, str_find(text, S("/p/two")) + 1, text.len), S("/p/two")),
             STR_NPOS);
    cmdrules_clear(&r);
    CHECK(cmdrules_load_project(&r, file, S("/p/two")));
    CHECK(cmdrules_allows(&r, S("npm test")) && cmdrules_allows(&r, S("go test")));
    CHECK(!cmdrules_save_project(arena, file, S("/p/one"), S("a && b"), &why));
    CHECK_STR(why, S("\"a && b\" cannot be a rule"));
    // At most CMDRULES_PER_PROJECT rules a project.
    for (u32 i = 0; i < CMDRULES_PER_PROJECT - 2; i++)
        CHECK(cmdrules_save_project(arena, file, S("/p/one"), str_fmt(arena, "tool%u", i), &why));
    CHECK(!cmdrules_save_project(arena, file, S("/p/one"), S("one more"), &why));
    CHECK(str_find(why, S("rules already")) != STR_NPOS);
    // A file that cannot be written says so.
    char *nowhere = str_cstr(arena, str_fmt(arena, "%s/missing/rules.json", dir));
    why = S("");
    CHECK(!cmdrules_save_project(arena, nowhere, S("/p/one"), S("make"), &why));
    CHECK(str_find(why, S("cannot be written")) != STR_NPOS);
    CHECK_STR(cmdrules_suggest(arena, S("make")), S("make"));
    os_write_file(file, S("[1]"));
    CHECK(!cmdrules_load_project(&r, file, S("/p/one")));
    CHECK(!cmdrules_save_project(arena, file, S("/p/one"), S("make"), &why));
    cmdrules_free(&r);
    rm_tree(dir);
    arena_free(arena);
}

// A pasted picture is kept under a name made of its contents, once, in a folder made for it.
TEST(threads_pasted_image_kept_by_its_contents) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    CHECK(dir != NULL);
    char *images = str_cstr(arena, str_fmt(arena, "%s/deep/images", dir));
    Str bytes = S("\x89PNG\r\n\x1a\nnot really a picture");
    char name[THREAD_IMAGE_NAME_MAX], again[THREAD_IMAGE_NAME_MAX], other[THREAD_IMAGE_NAME_MAX];
    CHECK(thread_save_image(images, bytes, "png", name));
    // The first 16 hex digits of the SHA-256 of the bytes.
    CHECK_STR(str_from_cstr(name), S("pasted-a010b05bd441d6c7.png"));
    Str back = {0};
    CHECK(os_read_file(arena, str_cstr(arena, str_fmt(arena, "%s/%s", images, name)), &back));
    CHECK_STR(back, bytes);
    CHECK(thread_save_image(images, bytes, "png", again));
    CHECK_STR(str_from_cstr(again), str_from_cstr(name));
    CHECK(thread_save_image(images, S("GIF89a other"), "gif", other));
    CHECK(str_ends_with(str_from_cstr(other), S(".gif")));
    CHECK(strcmp(other, name) != 0);
    // Nothing to keep, or an extension that is not a picture's: no file, no name.
    CHECK(!thread_save_image(images, S(""), "png", other));
    CHECK_EQ(other[0], 0);
    CHECK(!thread_save_image(images, bytes, "sh", other));
    CHECK_EQ(other[0], 0);
    // A folder that cannot be written: no name is given for a file that is not there.
    char *locked = str_cstr(arena, str_fmt(arena, "%s/locked", dir));
    CHECK(os_make_dir(locked));
    CHECK_EQ(chmod(locked, 0500), 0);
    CHECK(!thread_save_image(locked, bytes, "png", other));
    CHECK_EQ(other[0], 0);
    chmod(locked, 0700);
    rm_tree(dir);
    arena_free(arena);
}

TEST(threads_pasted_image_names) {
    CHECK(thread_image_name_valid(S("pasted-0123456789abcdef.png")));
    CHECK(thread_image_name_valid(S("pasted-0123456789abcdef.jpg")));
    CHECK(thread_image_name_valid(S("pasted-0123456789abcdef.gif")));
    CHECK(thread_image_name_valid(S("pasted-0123456789abcdef.webp")));
    static const char *const bad[] = {
        "",
        "pic.png",
        "pasted-0123456789abcde.png",   // 15 digits
        "pasted-0123456789abcdef0.png", // 17
        "pasted-0123456789ABCDEF.png",
        "pasted-0123456789abcdeg.png",
        "pasted-g123456789abcdef.png", // the first digit is checked too
        "pasted-0123456789abcdef.svg",
        "pasted-0123456789abcdef.png/",
        "pasted-0123456789abcdef.",
        "pasted-0123456789abcdef",
        "pasted-../../../etc/pas.png",
        "x/pasted-0123456789abcdef.png",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        if (thread_image_name_valid(str_from_cstr(bad[i])))
            test_fail(__FILE__, __LINE__, "taken: %s", bad[i]);
}

// --- the control socket -------------------------------------------------------------------------

#include "net/control.h"

#include <pthread.h>

TEST(control_parse_requests) {
    Arena *arena = arena_new(0);
    ControlRequest r;
    int code;
    Str why;
    CHECK(control_parse(arena, S("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"ping\"}"), &r, &code,
                        &why));
    CHECK_STR(r.id, S("7"));
    CHECK_STR(r.method, S("ping"));
    CHECK(r.params && r.params->type == JSON_OBJECT);
    CHECK(control_parse(arena,
                        S("{\"jsonrpc\":\"2.0\",\"id\":\"a\",\"method\":\"thread.send\","
                          "\"params\":{\"id\":\"x\",\"text\":\"hi\"}}"),
                        &r, &code, &why));
    CHECK_STR(r.id, S("\"a\""));
    CHECK_STR(json_str(json_get(r.params, "text"), S("")), S("hi"));
    static const struct {
        const char *line;
        int code;
        bool has_id;
    } bad[] = {
        {"not json", CONTROL_PARSE_ERROR, false},
        {"[1]", CONTROL_INVALID_REQUEST, false},
        {"{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}", CONTROL_INVALID_REQUEST, false},
        {"{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"ping\"}", CONTROL_INVALID_REQUEST, true},
        {"{\"jsonrpc\":\"2.0\",\"id\":{},\"method\":\"ping\"}", CONTROL_INVALID_REQUEST, false},
        {"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":3}", CONTROL_INVALID_REQUEST, true},
        {"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"\"}", CONTROL_INVALID_REQUEST, true},
        {"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\",\"params\":[1]}", CONTROL_INVALID_PARAMS,
         true},
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        bool ok = control_parse(arena, str_from_cstr(bad[i].line), &r, &code, &why);
        if (ok || code != bad[i].code || (r.id.len > 0) != bad[i].has_id)
            test_fail(__FILE__, __LINE__, "%s: ok %d code %d", bad[i].line, ok, code);
    }
    // The socket's place: per user, per project, in a private folder.
    Str p1 = control_socket_path(arena, S("/a/project"), false);
    Str p2 = control_socket_path(arena, S("/another"), false);
    CHECK(!str_eq(p1, p2));
    CHECK(str_ends_with(p1, S(".sock")));
    CHECK(p1.len < 104); // what a Unix socket's address holds
    arena_free(arena);
}

typedef struct CallArgs {
    const char *path, *method, *params;
    bool ok;
    int code;
    char result[256], error[256];
} CallArgs;

static void *call_thread(void *arg) {
    CallArgs *c = arg;
    Arena *arena = arena_new(0);
    Str result, error = S("");
    c->ok = control_call(c->path, str_from_cstr(c->method), str_from_cstr(c->params), 10000, arena,
                         &result, &error, &c->code);
    snprintf(c->result, sizeof c->result, "%.*s", STR_ARG(result));
    snprintf(c->error, sizeof c->error, "%.*s", STR_ARG(error));
    arena_free(arena);
    return NULL;
}

// A server answering three clients: one at once, one later, one with an error.
TEST(control_server_and_client) {
    Arena *arena = arena_new(0);
    char *dir = temp_dir(arena);
    char *path = str_cstr(arena, str_fmt(arena, "%s/c.sock", dir));
    Str why = S("");
    ControlServer *s = control_listen(path, NULL, NULL, &why, arena);
    CHECK(s != NULL);
    if (!s) return;
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    // A second server on the same path is refused while this one answers.
    CHECK(control_listen(path, NULL, NULL, &why, arena) == NULL);
    CallArgs calls[3] = {{.path = path, .method = "ping", .params = "{\"n\":1}"},
                         {.path = path, .method = "wait", .params = "{}"},
                         {.path = path, .method = "nope", .params = "{}"}};
    pthread_t threads[3];
    for (int i = 0; i < 3; i++) pthread_create(&threads[i], NULL, call_thread, &calls[i]);
    u32 answered = 0, waiting = 0;
    Str wait_id = S("");
    u64 start = os_now_ns();
    while (answered < 3 && os_now_ns() - start < 10000000000ull) {
        ControlRequest *reqs;
        ArenaMark scratch = scratch_begin(arena);
        u32 n = control_poll(s, scratch.arena, &reqs);
        for (u32 i = 0; i < n; i++) {
            if (str_eq(reqs[i].method, S("ping"))) {
                CHECK_EQ(json_int(json_get(reqs[i].params, "n"), 0), 1);
                control_reply(s, reqs[i].client, reqs[i].id, S("\"pong\""));
                answered++;
            } else if (str_eq(reqs[i].method, S("wait"))) {
                waiting = reqs[i].client;
                wait_id = str_dup(arena, reqs[i].id);
            } else {
                control_fail(s, reqs[i].client, reqs[i].id, CONTROL_NO_METHOD, S("no such method"));
                answered++;
            }
        }
        // The wait is answered once the others are.
        if (answered == 2 && wait_id.len && control_client_alive(s, waiting)) {
            control_reply(s, waiting, wait_id, S("{\"state\":\"idle\"}"));
            answered++;
        }
        scratch_end(scratch);
        os_sleep_ms(2);
    }
    // What is still to be written goes out.
    for (int k = 0; k < 50; k++) {
        ControlRequest *reqs;
        ArenaMark scratch = scratch_begin(arena);
        control_poll(s, scratch.arena, &reqs);
        scratch_end(scratch);
        os_sleep_ms(2);
    }
    for (int i = 0; i < 3; i++) pthread_join(threads[i], NULL);
    CHECK(calls[0].ok && !strcmp(calls[0].result, "\"pong\""));
    CHECK(calls[1].ok && !strcmp(calls[1].result, "{\"state\":\"idle\"}"));
    CHECK(!calls[2].ok && calls[2].code == CONTROL_NO_METHOD);
    CHECK(!strcmp(calls[2].error, "no such method"));
    control_close(s);
    CHECK(!os_file_info(path).exists);
    // Nobody there.
    CallArgs none = {.path = path, .method = "ping", .params = "{}"};
    call_thread(&none);
    CHECK(!none.ok && none.code == -1);
    rm_tree(dir);
    arena_free(arena);
}

// In a shared /tmp anybody can make the folder first: one that is not this user's own private
// folder is not where a socket goes, nor where one is looked for.
TEST(control_socket_folder_has_to_be_private) {
    Arena *arena = arena_new(0);
    char base[] = "/tmp/wye_ctl_XXXXXX", other[] = "/tmp/wye_ctl_other_XXXXXX";
    CHECK(mkdtemp(base) != NULL && mkdtemp(other) != NULL);
    char *was_run = getenv("XDG_RUNTIME_DIR") ? strdup(getenv("XDG_RUNTIME_DIR")) : NULL;
    setenv("XDG_RUNTIME_DIR", base, 1);
    char *dir = str_cstr(arena, str_fmt(arena, "%s/wye-%u", base, (unsigned)getuid()));

    // Not there yet: made private.
    Str path = control_socket_path(arena, S("/a/project"), true);
    struct stat st;
    CHECK(path.len && stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700);
    // Open to others: put right by the one who makes it, refused by the one who only looks.
    chmod(dir, 0755);
    CHECK_EQ(control_socket_path(arena, S("/a/project"), false).len, 0);
    CHECK(control_socket_path(arena, S("/a/project"), true).len > 0);
    CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700);
    // A link to somewhere else, as another user would leave.
    rmdir(dir);
    CHECK_EQ(symlink(other, dir), 0);
    CHECK_EQ(control_socket_path(arena, S("/a/project"), true).len, 0);
    CHECK_EQ(control_socket_path(arena, S("/a/project"), false).len, 0);
    unlink(dir);
    // No folder: nothing to find, and nothing wrong.
    CHECK(control_socket_path(arena, S("/a/project"), false).len > 0);

    if (was_run)
        setenv("XDG_RUNTIME_DIR", was_run, 1);
    else
        unsetenv("XDG_RUNTIME_DIR");
    free(was_run);
    rmdir(base);
    rmdir(other);
    arena_free(arena);
}
