// Tests of the agent's threads as they outlive a run (ai/thread_file), and of what a thread is
// doing as the person and scripts see it.
#include "test.h"

#include "ai/thread_file.h"
#include "platform/os.h"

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
    CHECK_EQ(back.updated, 1700000100);
    CHECK(back.unseen && back.shown && !back.archived);
    CHECK_EQ(back.order, 2);
    CHECK_STR(back.draft, r.draft);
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
    array_free(&json);
    thread_record_free(&back);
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
        if (i == 2) r.name[0] = 0; // titled from its first message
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
        CHECK_STR(str_from_cstr(list[1].title), S("Fix the parser"));
        CHECK(list[2].archived);
        CHECK(list[1].failed && list[1].unseen);
        CHECK_EQ(list[1].messages, 1);
        CHECK(list[3].broken);
    }
    ThreadRecord back;
    Str why;
    CHECK(thread_load(threads, ids[1], &back, arena, &why));
    CHECK_EQ(back.conversation.messages.len, 4);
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
