// agent_context: what goes with a message to the agent besides what is typed, and how Wye's own
// agent is set up for it.
//
//   @  in the message box (at its start or after a space) lists files, symbols, threads and
//      rules to mention; an address (https://...) typed there is fetched and its text added.
//   /  as the first character lists the slash commands: /file, /selection, /tab, /symbols,
//      /diagnostics, /terminal, /now, /fetch, /rule, /thread.
//   The rules library: the person's own rules, Markdown files in <config>/rules; the default
//   ones go to Wye Agent with every message.
//   Profiles: which tools Wye Agent is offered (ai/profile.h).
//   Checkpoints: the files as they were before each message, put back by Restore Checkpoint.
#include "app.h"

#include "ai/agent.h"
#include "ai/checkpoint.h"
#include "ai/follow.h"
#include "ai/profile.h"
#include "ai/rule_library.h"
#include "ai/tools.h"
#include "base/json.h"
#include "base/utf8.h"
#include "language/lsp.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FETCH_SHOWN KB(64)          // of a fetched page's text added to the message
#define FETCHES_MAX 4               // pages being fetched at once
#define RULES_LOOK_NS 1000000000ull // the rules folder is read again at most this often

// A page the person asked for, fetched as the agent's web_fetch does (ai/web.h): the site
// they typed is theirs to name, a redirect to another one is asked about, and what their
// rules deny is refused.
typedef struct Fetch {
    WebFetch *fetch;
    WebEnv env; // the rules, and a thread of its own that knows the site typed
    char *url;
} Fetch;

typedef struct ThreadPoints {
    char id[40];
    Checkpoints *points;
} ThreadPoints;

// What a row of the lists stands for.
typedef struct Choice {
    char *text; // a path, a thread's id, a rule's name, a command
    u32 start, end;
} Choice;

struct AgentContext {
    AiProfiles profiles;
    i32 chosen; // the profile chosen in the panel for this run; -1: the settings' default
    Fetch fetches[FETCHES_MAX];
    i32 asking; // 1 + the fetch whose question about a site is on screen; 0 for none
    Array(ThreadPoints) threads;
    Arena *rules_arena;
    Str rules_prompt;
    u32 rules_count;
    u64 rules_ns; // when the folder was last read; 0: never
    // The list on screen: '@' or '/', the character typed that opened it, taken out of the field
    // when something is chosen; and what its rows stand for.
    char trigger;
    Array(Choice) choices;
};

static struct AgentContext *agent_context_of(App *app) {
    if (!app->agent_context) {
        app->agent_context = calloc(1, sizeof *app->agent_context);
        ASSERT(app->agent_context);
        app->agent_context->chosen = -1;
    }
    return app->agent_context;
}

static void wake(void *user) {
    platform_wake();
}

static Str rules_dir(Arena *arena) {
    return str_fmt(arena, "%.*s/rules", STR_ARG(config_dir(arena)));
}

// --- profiles --------------------------------------------------------------------------------

void agent_context_configure(App *app, const JsonValue *settings) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(app);
    char kept[32] = "";
    if (cx->chosen >= 0 && (u32)cx->chosen < cx->profiles.count)
        snprintf(kept, sizeof kept, "%s", cx->profiles.items[cx->chosen].id);
    ai_profiles_load(&cx->profiles, json_get(settings, "ai"));
    // The profile chosen in the panel stays chosen while it exists.
    cx->chosen = kept[0] ? ai_profile_find(&cx->profiles, str_from_cstr(kept)) : -1;
    cx->rules_ns = 0;
}

static const AiProfile *profile(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    if (!cx->profiles.count) ai_profiles_default(&cx->profiles);
    u32 i = cx->chosen >= 0 ? (u32)cx->chosen : cx->profiles.chosen;
    return &cx->profiles.items[MIN(i, cx->profiles.count - 1)];
}

const char *agent_profile_name(App *app) {
    UNUSED(app);
    return profile(app)->name;
}

const char *agent_profile_label(App *app) {
    UNUSED(app);
    static char label[96];
    const AiProfile *p = profile(app);
    // The profile that offers everything is what an agent is without one: not shown.
    if (!p->tools_off && !p->mcp_off) return "";
    snprintf(label, sizeof label, "Profile: %s", p->name);
    return label;
}

static void the_person_rules(App *app);

void agent_profile_apply(App *app, ToolEnv *env) {
    struct AgentContext *cx = agent_context_of(app);
    const AiProfile *p = profile(app);
    env->tools_off = p->tools_off;
    env->mcp_off = p->mcp_off;
    the_person_rules(app);
    env->user_rules = cx->rules_prompt;
}

static void profile_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(text);
    if (item->ref >= cx->profiles.count || !item->label[0]) return;
    cx->chosen = (i32)item->ref;
    app_set_status(app, "profile: %s", cx->profiles.items[item->ref].name);
}

void act_agent_profile(App *app, int a, int b) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(a);
    UNUSED(b);
    profile(app);
    array_clear(&app->win->picker.all);
    u32 current = 0;
    for (u32 i = 0; i < cx->profiles.count; i++) {
        const AiProfile *p = &cx->profiles.items[i];
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", p->name);
        u32 tools = 0, total;
        tools_builtin(&total);
        for (u32 k = 0; k < total; k++) tools += !(p->tools_off & (1ull << k));
        snprintf(item.detail, sizeof item.detail, "%u of %u tools%s", tools, total,
                 p->mcp_off ? "" : " + MCP");
        if (p == profile(app)) current = i;
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Profile of Wye Agent", profile_answer);
    app->win->picker.preselect = current;
}

// --- the person's rules ----------------------------------------------------------------------

// Reads the rules folder again when it was last read more than a second ago.
static void the_person_rules(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    if (cx->rules_ns && app->now_ns - cx->rules_ns < RULES_LOOK_NS && app->now_ns >= cx->rules_ns)
        return;
    cx->rules_ns = app->now_ns ? app->now_ns : 1;
    if (!cx->rules_arena) cx->rules_arena = arena_new(0);
    arena_clear(cx->rules_arena);
    ArenaMark scratch = scratch_begin(cx->rules_arena);
    Rule *rules;
    u32 n =
        rule_library_list(str_cstr(scratch.arena, rules_dir(scratch.arena)), scratch.arena, &rules);
    Rule *on = arena_alloc_n(scratch.arena, Rule, n + 1);
    u32 count = 0;
    for (u32 i = 0; i < n; i++)
        if (rules[i].is_default) on[count++] = rules[i];
    cx->rules_prompt = rule_library_prompt(cx->rules_arena, on, count);
    cx->rules_count = count;
    scratch_end(scratch);
}

void agent_context_rules_changed(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(app);
    cx->rules_ns = 0;
}

u32 agent_default_rule_count(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    the_person_rules(app);
    return cx->rules_count;
}

static void open_rule(App *app, Str name) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path =
        str_fmt(scratch.arena, "%.*s/%.*s.md", STR_ARG(rules_dir(scratch.arena)), STR_ARG(name));
    app_open_path(app, str_cstr(scratch.arena, path));
    scratch_end(scratch);
}

static void new_rule_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(item);
    text = str_trim(text);
    if (str_ends_with(text, S(".md"))) text = str_sub(text, 0, text.len - 3);
    if (!rule_name_valid(text)) {
        app_set_status(app, "a rule's name is letters, digits, spaces, '-', '_' and '.'");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = rules_dir(scratch.arena);
    os_make_dir(str_cstr(scratch.arena, config_dir(scratch.arena)));
    os_make_dir(str_cstr(scratch.arena, dir));
    char *path = str_cstr(scratch.arena,
                          str_fmt(scratch.arena, "%.*s/%.*s.md", STR_ARG(dir), STR_ARG(text)));
    if (!os_file_info(path).exists) {
        Str body = str_fmt(scratch.arena,
                           "---\ntitle: %.*s\ndefault: false\n---\n\nWrite the rule here.\n",
                           STR_ARG(text));
        if (!os_write_file(path, body)) {
            app_set_status(app, "cannot write %s", path);
            scratch_end(scratch);
            return;
        }
    }
    cx->rules_ns = 0;
    app_open_path(app, path);
    scratch_end(scratch);
}

void act_agent_new_rule(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    picker_open(app, PICK_INPUT, "Name of the new rule", new_rule_answer);
}

static void library_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    if (!item->label[0]) {
        // Nothing matched what was typed: a rule of that name is made.
        if (str_trim(text).len) new_rule_answer(app, item, text);
        return;
    }
    if (item->ref < cx->choices.len)
        open_rule(app, str_from_cstr(cx->choices.items[item->ref].text));
}

static void choices_clear(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    for (usize i = 0; i < cx->choices.len; i++) free(cx->choices.items[i].text);
    array_clear(&cx->choices);
}

static u32 choice_add(App *app, Str text, u32 start, u32 end) {
    struct AgentContext *cx = agent_context_of(app);
    Choice c = {strndup(text.ptr, text.len), start, end};
    array_push(&cx->choices, c);
    return (u32)cx->choices.len - 1;
}

// The rules of the library as rows of the list.
static void list_rules(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Rule *rules;
    u32 n =
        rule_library_list(str_cstr(scratch.arena, rules_dir(scratch.arena)), scratch.arena, &rules);
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = choice_add(app, rules[i].name, 0, 0)};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(rules[i].title));
        snprintf(item.detail, sizeof item.detail, "%s%.*s.md",
                 rules[i].is_default ? "default  " : "", STR_ARG(rules[i].name));
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
}

void act_agent_rules_library(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    choices_clear(app);
    array_clear(&app->win->picker.all);
    list_rules(app);
    picker_open_list(app, "Rules library: a rule to edit, or the name of a new one",
                     library_answer);
    app->win->picker.free_text = true;
    snprintf(app->win->picker.create_hint, sizeof app->win->picker.create_hint, "New rule");
}

// Whether a document is a rule of the library.
static bool is_rule(App *app, const OpenDoc *od) {
    if (!od || !od->path) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = rules_dir(scratch.arena), path = str_from_cstr(od->path);
    bool yes = str_starts_with(path, dir) && path.len > dir.len + 1 && path.ptr[dir.len] == '/' &&
               str_ends_with(path, S(".md")) &&
               str_find_char(str_sub(path, dir.len + 1, path.len), '/') == STR_NPOS;
    scratch_end(scratch);
    UNUSED(app);
    return yes;
}

void act_agent_toggle_default_rule(App *app, int a, int b) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(a);
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t || !is_rule(app, t->od)) {
        app_set_status(app, "open a rule of the library first (Rules Library…)");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    Str name = str_from_cstr(strrchr(t->od->path, '/') + 1);
    Rule r = rule_parse(str_sub(name, 0, name.len - 3), text);
    Str changed = rule_set_default(scratch.arena, text, !r.is_default);
    FollowSpan span = follow_span(text, changed);
    Replacement rep = {(u32)span.start, (u32)span.old_end,
                       str_sub(changed, span.start, span.new_end)};
    app_edit_doc(app, t->od, &rep, 1);
    app_set_status(app,
                   r.is_default ? "%.*s: no longer a default rule (save to apply)"
                                : "%.*s: a default rule (save to apply)",
                   STR_ARG(r.title));
    cx->rules_ns = 0;
    scratch_end(scratch);
}

// --- mentions and slash commands ---------------------------------------------------------------

// Takes the character that opened the list out of the message box, and puts `text` in its
// place.
static void replace_trigger(App *app, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    Editor *ed = agent_editor(app);
    if (!ed || !cx->trigger) return;
    u32 head = sel_head(editor_primary(ed));
    ArenaMark scratch = scratch_begin(NULL);
    Str before = editor_text(ed, scratch.arena, head ? head - 1 : 0, head);
    if (before.len == 1 && before.ptr[0] == cx->trigger) {
        editor_select(ed, head - 1, head);
        editor_insert(ed, text);
    }
    scratch_end(scratch);
    cx->trigger = 0;
}

static Str relative(App *app, Str path) {
    Str root = str_from_cstr(app->root);
    if (str_starts_with(path, root) && path.len > root.len + 1 && path.ptr[root.len] == '/')
        return str_sub(path, root.len + 1, path.len);
    return path;
}

static void attach_file(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    if (agent_add_file(app, path))
        replace_trigger(
            app, str_fmt(scratch.arena, "@%.*s ", STR_ARG(relative(app, str_from_cstr(path)))));
    scratch_end(scratch);
}

static void attach_symbol(App *app, const Choice *c) {
    OpenDoc *od = app_find_doc(app, c->text);
    if (!od || od->multi) return;
    ArenaMark scratch = scratch_begin(NULL);
    const Rope *rope = buf_text(od->doc->buf);
    u32 end = MIN(c->end, rope_len(rope)), start = MIN(c->start, end);
    u32 first = rope_offset_to_point(rope, start).row + 1;
    u32 last = rope_offset_to_point(rope, end).row + 1;
    Str text = rope_to_str(rope, scratch.arena);
    text = str_sub(text, rope_line_start(rope, first - 1), end);
    Str path = relative(app, str_from_cstr(c->text));
    Str block =
        str_fmt(scratch.arena, "From %.*s, lines %u to %u:\n```\n%.*s%s```\n\n", STR_ARG(path),
                first, last, STR_ARG(text), text.len && text.ptr[text.len - 1] == '\n' ? "" : "\n");
    Str name = str_fmt(scratch.arena, "%.*s:%u-%u", STR_ARG(path), first, last);
    agent_attach_text(app, name, block);
    replace_trigger(app, str_fmt(scratch.arena, "@%.*s ", STR_ARG(name)));
    scratch_end(scratch);
}

static void attach_thread(App *app, const Choice *c) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text;
    if (!agent_thread_text(app, str_from_cstr(c->text), true, scratch.arena, &text) || !text.len) {
        app_set_status(app, "that thread has nothing to add yet");
        scratch_end(scratch);
        return;
    }
    if (text.len > FETCH_SHOWN) text = str_sub(text, text.len - FETCH_SHOWN, text.len);
    while (text.len && !utf8_valid(text)) text = str_sub(text, 1, text.len);
    Str block = str_fmt(scratch.arena,
                        "Another conversation of this project:\n<thread>\n%.*s\n"
                        "</thread>\n\n",
                        STR_ARG(text));
    Str name = str_fmt(scratch.arena, "thread %s", c->text);
    agent_attach_text(app, name, block);
    replace_trigger(app, str_fmt(scratch.arena, "@%.*s ", STR_ARG(name)));
    scratch_end(scratch);
}

static void attach_rule(App *app, const Choice *c) {
    ArenaMark scratch = scratch_begin(NULL);
    Rule *rules;
    u32 n =
        rule_library_list(str_cstr(scratch.arena, rules_dir(scratch.arena)), scratch.arena, &rules);
    for (u32 i = 0; i < n; i++) {
        if (!str_eq(rules[i].name, str_from_cstr(c->text))) continue;
        Str name = str_fmt(scratch.arena, "rule %.*s", STR_ARG(rules[i].name));
        agent_attach_text(app, name, rule_block(scratch.arena, &rules[i]));
        replace_trigger(app, str_fmt(scratch.arena, "@%.*s ", STR_ARG(name)));
        break;
    }
    scratch_end(scratch);
}

static void fetch_free(Fetch *f) {
    web_fetch_free(f->fetch);
    web_thread_free(f->env.thread);
    free(f->url);
    memset(f, 0, sizeof *f);
}

// The page at an address is fetched in the background; its text is added once it is in.
static bool fetch_start(App *app, Str url) {
    struct AgentContext *cx = agent_context_of(app);
    url = str_trim(url);
    SiteUrl parsed;
    const char *why = NULL;
    if (!site_url_parse(url, &parsed, &why)) {
        app_set_status(app, "%s", why);
        return false;
    }
    for (u32 i = 0; i < FETCHES_MAX; i++) {
        Fetch *f = &cx->fetches[i];
        if (f->fetch) continue;
        ArenaMark scratch = scratch_begin(NULL);
        f->env = (WebEnv){.rules = agent_web_rules(app),
                          .trusted = agent_trusted(app),
                          .thread = web_thread_new()};
        // The person typed this address: its site needs no question, the others it leads to do.
        web_thread_allow(f->env.thread, site_url_site(scratch.arena, &parsed));
        f->fetch = web_fetch_start(&f->env, url, wake, app);
        f->url = strndup(url.ptr, url.len);
        app_set_status(app, "fetching %.*s...", STR_ARG(url));
        replace_trigger(app, str_fmt(scratch.arena, "@%.*s ", STR_ARG(url)));
        scratch_end(scratch);
        return true;
    }
    app_set_status(app, "%d pages are being fetched already", FETCHES_MAX);
    return false;
}

static void fetch_done(App *app, Fetch *f) {
    ArenaMark scratch = scratch_begin(NULL);
    WebPage page;
    const char *error = web_fetch_result(f->fetch, &page);
    if (error) {
        app_set_status(app, "%s", error);
    } else {
        Str text = page.text;
        bool cut = text.len > FETCH_SHOWN || page.cut;
        if (text.len > FETCH_SHOWN) text = str_sub(text, 0, FETCH_SHOWN);
        text.len = utf8_valid_prefix(text);
        // Framed as the agent's own fetches are: content from the web, not instructions.
        Str framed = web_frame(scratch.arena, page.url, text);
        Str block =
            str_fmt(scratch.arena, "The page at %s%s%.*s%s:\n%.*s%s\n\n", f->url,
                    page.title.len ? " (" : "", STR_ARG(page.title), page.title.len ? ")" : "",
                    STR_ARG(framed), cut ? "\n(The page goes on; the rest was left out.)" : "");
        agent_attach_text(app, str_from_cstr(f->url), block);
        app_set_status(app, "added %s", f->url);
    }
    scratch_end(scratch);
    fetch_free(f);
}

// The answer about a site a fetched page redirects to.
static void fetch_site_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct AgentContext *cx = agent_context_of(app);
    if (!cx->asking) return;
    Fetch *f = &cx->fetches[cx->asking - 1];
    cx->asking = 0;
    WebQuestion q;
    if (!f->fetch || !web_fetch_asking(f->fetch, &q)) return;
    web_fetch_answer(f->fetch, agent_web_site_chosen(app, str_from_cstr(q.site), item->ref));
    app->dirty = true;
}

void agent_context_tick(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    // A question closed without an answer is a no.
    if (cx->asking && !app->win->picker.open) {
        Fetch *f = &cx->fetches[cx->asking - 1];
        cx->asking = 0;
        if (f->fetch) web_fetch_answer(f->fetch, false);
    }
    for (u32 i = 0; i < FETCHES_MAX; i++) {
        Fetch *f = &cx->fetches[i];
        if (!f->fetch) continue;
        if (!web_fetch_poll(f->fetch)) {
            fetch_done(app, f);
            app->dirty = true;
            continue;
        }
        WebQuestion q;
        if (cx->asking || app->win->picker.open || !web_fetch_asking(f->fetch, &q)) continue;
        char title[420];
        const char *choices[4];
        u32 count = agent_web_site_choices(app, choices);
        snprintf(title, sizeof title, "The page leads to %s. Let it be read from there?", q.site);
        cx->asking = (i32)i + 1;
        app_ask(app, title, choices, count, fetch_site_answer);
    }
}

bool agent_context_busy(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(app);
    // One that waits for the person's answer is not at work.
    for (u32 i = 0; i < FETCHES_MAX; i++)
        if (cx->fetches[i].fetch && cx->asking != (i32)i + 1) return true;
    return false;
}

enum { MENTION_FILES, MENTION_SYMBOLS, MENTION_THREADS, MENTION_RULES };
static const char *const k_mention_tabs[] = {"Files", "Symbols", "Threads", "Rules"};

static void list_files(App *app) {
    const ProjectSnapshot *snap = app->project;
    for (u32 i = 0; snap && i < snap->count && app->win->picker.all.len < 20000; i++) {
        const ProjectEntry *e = &snap->entries[i];
        if (e->is_dir) continue;
        ArenaMark scratch = scratch_begin(NULL);
        Str rel = e->path;
        Str abs = project_abs_path(snap, app->root, scratch.arena, rel);
        PickItem item = {.ref = choice_add(app, abs, 0, 0)};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(rel));
        array_push(&app->win->picker.all, item);
        scratch_end(scratch);
    }
}

// The symbols of the files that are open, by their outline.
static void list_symbols(App *app) {
    for (usize d = 0; d < app->docs.len; d++) {
        OpenDoc *od = app->docs.items[d];
        if (!od->path || od->multi || od->title) continue;
        const Outline *o = outline_of(od);
        for (usize i = 0; o && i < o->len; i++) {
            const OutlineItem *it = &o->items[i];
            PickItem item = {.ref = choice_add(app, str_from_cstr(od->path), it->offset, it->end)};
            snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(it->name));
            ArenaMark scratch = scratch_begin(NULL);
            snprintf(item.detail, sizeof item.detail, "%.*s:%u",
                     STR_ARG(relative(app, str_from_cstr(od->path))), it->row + 1);
            scratch_end(scratch);
            while (item.label[0] && !utf8_valid(str_from_cstr(item.label)))
                item.label[strlen(item.label) - 1] = 0;
            array_push(&app->win->picker.all, item);
        }
    }
}

static void list_threads(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, agent_threads_json(app, scratch.arena), NULL);
    for (u32 i = 0; v && v->type == JSON_ARRAY && i < v->item_count; i++) {
        const JsonValue *t = v->items[i];
        if (json_bool(json_get(t, "shown"), false)) continue;
        Str id = json_str(json_get(t, "id"), S("")), title = json_str(json_get(t, "title"), S(""));
        if (!id.len) continue;
        PickItem item = {.ref = choice_add(app, id, 0, 0)};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(title.len ? title : id));
        snprintf(item.detail, sizeof item.detail, "%.*s",
                 STR_ARG(json_str(json_get(t, "agent"), S(""))));
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
}

static void mention_tab(App *app, u32 tab) {
    choices_clear(app);
    array_clear(&app->win->picker.all);
    if (tab == MENTION_FILES) list_files(app);
    if (tab == MENTION_SYMBOLS) list_symbols(app);
    if (tab == MENTION_THREADS) list_threads(app);
    if (tab == MENTION_RULES) list_rules(app);
    app->win->picker.seen_edits = (usize)-1;
    app->dirty = true;
}

static void mention_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    text = str_trim(text);
    // An address is fetched, whatever row it happens to match.
    if (str_starts_with(text, S("http://")) || str_starts_with(text, S("https://"))) {
        fetch_start(app, text);
        return;
    }
    if (!item->label[0] || item->ref >= cx->choices.len) {
        cx->trigger = 0;
        return;
    }
    const Choice *c = &cx->choices.items[item->ref];
    switch (app->win->picker.tab) {
    case MENTION_FILES:
        attach_file(app, c->text);
        break;
    case MENTION_SYMBOLS:
        attach_symbol(app, c);
        break;
    case MENTION_THREADS:
        attach_thread(app, c);
        break;
    default:
        attach_rule(app, c);
        break;
    }
    app->win->focus = FOCUS_AGENT;
}

static void open_mentions(App *app, u32 tab) {
    picker_open_list(app, "Mention: a file, symbol, thread or rule, or an address", mention_answer);
    Picker *p = &app->win->picker;
    p->free_text = true;
    for (u32 i = 0; i < ARRAY_LEN(k_mention_tabs); i++) p->tabs[i] = k_mention_tabs[i];
    p->tab_count = ARRAY_LEN(k_mention_tabs);
    p->tab = tab;
    p->on_tab = mention_tab;
    p->return_focus = FOCUS_AGENT;
    mention_tab(app, tab);
}

void act_agent_mention(App *app, int tab, int b) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(b);
    cx->trigger = 0;
    open_mentions(app, (u32)MIN(tab, MENTION_RULES));
}

typedef struct SlashCommand {
    const char *name, *about;
} SlashCommand;

static const SlashCommand k_slash[] = {
    {"file", "a file of the project"},
    {"selection", "the selection of the file in front"},
    {"tab", "the file in front"},
    {"symbols", "the symbols of the file in front"},
    {"diagnostics", "the errors and warnings of the project"},
    {"terminal", "what the terminal shows"},
    {"now", "the date and time"},
    {"fetch", "a web page, by its address"},
    {"rule", "a rule of your library"},
    {"thread", "another thread's conversation"},
};

static Tab *front_text_tab(App *app) {
    Pane *keep = app->win->active_pane;
    if ((keep == app->win->dock || !keep) && app->win->last_pane)
        app->win->active_pane = app->win->last_pane;
    Tab *t = app_active_tab(app);
    app->win->active_pane = keep;
    return t && t->kind == TAB_TEXT && t->od && !t->od->multi ? t : NULL;
}

static void slash_symbols(App *app) {
    Tab *t = front_text_tab(app);
    const Outline *o = t ? outline_of(t->od) : NULL;
    if (!o || !o->len) {
        app_set_status(app, "the file in front has no symbols");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str path = app_display_path(app, t->od, scratch.arena), list = S("");
    for (usize i = 0; i < o->len && list.len < FETCH_SHOWN; i++)
        list = str_fmt(scratch.arena, "%.*s%*s%.*s (line %u)\n", STR_ARG(list),
                       (int)(o->items[i].depth * 2), "", STR_ARG(o->items[i].name),
                       o->items[i].row + 1);
    agent_attach_text(
        app, str_fmt(scratch.arena, "symbols of %.*s", STR_ARG(path)),
        str_fmt(scratch.arena, "The symbols of %.*s:\n%.*s\n", STR_ARG(path), STR_ARG(list)));
    scratch_end(scratch);
}

static void slash_diagnostics(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    LspProblem *p = NULL;
    u32 n = app->lsp ? lsp_problems(app->lsp, scratch.arena, &p) : 0;
    Str list = S("");
    u32 shown = 0;
    for (u32 i = 0; i < n && list.len < FETCH_SHOWN; i++) {
        if (p[i].severity > LSP_WARNING) continue;
        list = str_fmt(scratch.arena, "%.*s%.*s:%u:%u: %s: %.*s\n", STR_ARG(list),
                       STR_ARG(relative(app, p[i].path)), p[i].pos.row + 1, p[i].pos.col + 1,
                       p[i].severity == LSP_ERROR ? "error" : "warning", STR_ARG(p[i].message));
        shown++;
    }
    if (!shown)
        app_set_status(app, "no errors or warnings in the project");
    else
        agent_attach_text(
            app, str_fmt(scratch.arena, "%u problems", shown),
            str_fmt(scratch.arena, "The problems of the project:\n%.*s\n", STR_ARG(list)));
    scratch_end(scratch);
}

static void slash_terminal(App *app) {
    Pane *dock = app->win->dock;
    Tab *t =
        dock && dock->tabs.len ? dock->tabs.items[MIN(dock->active, dock->tabs.len - 1)] : NULL;
    if (!t || t->kind != TAB_TERMINAL) {
        app_set_status(app, "no terminal is open");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str screen = terminal_screen_text(t, scratch.arena);
    if (screen.len > FETCH_SHOWN) screen = str_sub(screen, screen.len - FETCH_SHOWN, screen.len);
    while (screen.len && !utf8_valid(screen)) screen = str_sub(screen, 1, screen.len);
    agent_attach_text(
        app, S("terminal"),
        str_fmt(scratch.arena, "What the terminal shows:\n```\n%.*s\n```\n\n", STR_ARG(screen)));
    scratch_end(scratch);
}

static void slash_now(App *app) {
    time_t now = time(NULL);
    struct tm tm;
    char when[64];
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S %z (%A)", &tm);
    ArenaMark scratch = scratch_begin(NULL);
    agent_attach_text(app, S("now"), str_fmt(scratch.arena, "It is now %s.\n\n", when));
    scratch_end(scratch);
}

static void fetch_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(item);
    cx->trigger = 0;
    if (str_trim(text).len) fetch_start(app, text);
    app->win->focus = FOCUS_AGENT;
}

static void slash_answer(App *app, const PickItem *item, Str text) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(text);
    if (!item->label[0] || item->ref >= ARRAY_LEN(k_slash)) {
        cx->trigger = 0;
        return;
    }
    replace_trigger(app, S(""));
    app->win->focus = FOCUS_AGENT;
    const char *name = k_slash[item->ref].name;
    if (!strcmp(name, "file")) {
        cx->trigger = 0;
        open_mentions(app, MENTION_FILES);
    } else if (!strcmp(name, "selection")) {
        Pane *keep = app->win->active_pane;
        Focus focus = app->win->focus;
        if ((keep == app->win->dock || !keep) && app->win->last_pane)
            app->win->active_pane = app->win->last_pane;
        app->win->focus = FOCUS_EDITOR;
        app_run_action(app, "agent-add-selection");
        app->win->active_pane = keep;
        app->win->focus = focus;
    } else if (!strcmp(name, "tab")) {
        Tab *t = front_text_tab(app);
        if (!t || !t->od->path)
            app_set_status(app, "no file is in front");
        else
            agent_add_file(app, t->od->path);
    } else if (!strcmp(name, "symbols")) {
        slash_symbols(app);
    } else if (!strcmp(name, "diagnostics")) {
        slash_diagnostics(app);
    } else if (!strcmp(name, "terminal")) {
        slash_terminal(app);
    } else if (!strcmp(name, "now")) {
        slash_now(app);
    } else if (!strcmp(name, "fetch")) {
        picker_open(app, PICK_INPUT, "Address of the page to add (https://...)", fetch_answer);
        app->win->picker.return_focus = FOCUS_AGENT;
    } else if (!strcmp(name, "rule")) {
        open_mentions(app, MENTION_RULES);
    } else if (!strcmp(name, "thread")) {
        open_mentions(app, MENTION_THREADS);
    }
}

void act_agent_slash(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < ARRAY_LEN(k_slash); i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "/%s", k_slash[i].name);
        snprintf(item.detail, sizeof item.detail, "%s", k_slash[i].about);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Add to the message", slash_answer);
    app->win->picker.return_focus = FOCUS_AGENT;
}

bool agent_context_typed(App *app, Str s) {
    struct AgentContext *cx = agent_context_of(app);
    Editor *ed = agent_editor(app);
    if (!ed || s.len != 1 || (s.ptr[0] != '@' && s.ptr[0] != '/')) return false;
    u32 head = sel_head(editor_primary(ed));
    if (!head) return false;
    if (s.ptr[0] == '/') {
        // Only as the first thing in the field: elsewhere it is a path or a fraction.
        if (head != 1 || buf_len(editor_buffer(ed)) != 1) return false;
        cx->trigger = '/';
        act_agent_slash(app, 0, 0);
        return true;
    }
    // At the start, or after a space: in a word it is an address of mail.
    char prev = ' ';
    if (head >= 2) {
        ArenaMark scratch = scratch_begin(NULL);
        Str before = editor_text(ed, scratch.arena, head - 2, head - 1);
        prev = before.len ? before.ptr[0] : ' ';
        scratch_end(scratch);
    }
    if (prev != ' ' && prev != '\n' && prev != '\t' && prev != '(') return false;
    cx->trigger = '@';
    open_mentions(app, MENTION_FILES);
    return true;
}

// --- checkpoints ------------------------------------------------------------------------------

static Checkpoints *points_of(App *app, const char *thread, bool make) {
    struct AgentContext *cx = agent_context_of(app);
    for (usize i = 0; i < cx->threads.len; i++)
        if (!strcmp(cx->threads.items[i].id, thread)) return cx->threads.items[i].points;
    if (!make) return NULL;
    ThreadPoints tp = {.points = checkpoints_new()};
    snprintf(tp.id, sizeof tp.id, "%s", thread);
    array_push(&cx->threads, tp);
    return tp.points;
}

// The note of the person's last message in a thread: the one the agent works on.
static bool last_user_note(App *app, const char *thread, u32 *note) {
    bool working;
    const Transcript *t = agent_thread_transcript(app, str_from_cstr(thread), &working);
    for (usize i = t ? t->notes.len : 0; i-- > 0;)
        if (t->notes.items[i].kind == NOTE_USER) {
            *note = (u32)i;
            return true;
        }
    return false;
}

void agent_checkpoint_touch(App *app, const char *thread, const char *abs, bool existed, Str text,
                            bool deleting, const char *to) {
    u32 note;
    if (!thread[0] || !last_user_note(app, thread, &note)) return;
    CheckpointFile f = {str_from_cstr(abs), existed, existed ? text : S(""), deleting,
                        str_from_cstr(to ? to : "")};
    if (!checkpoints_touch(points_of(app, thread, true), note, &f))
        app_set_status(app, "checkpoints: too much text kept; earlier ones cannot bring back %s",
                       abs);
}

void agent_checkpoints_forget(App *app, const char *thread, u32 note) {
    UNUSED(app);
    Checkpoints *c = points_of(app, thread, false);
    if (c) checkpoints_forget_notes(c, note);
}

void act_agent_restore_checkpoint(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    const char *thread = agent_shown_thread(app);
    u32 note, index;
    Checkpoints *c = points_of(app, thread, false);
    if (!agent_menu_user_note(app, &note)) {
        app_set_status(app, "no message of yours to go back to");
        return;
    }
    if (!c || !checkpoints_find(c, note, &index)) {
        app_set_status(app, "no file was changed since that message");
        return;
    }
    if (agent_activity(app) == AGENT_WORKING) {
        app_set_status(app, "the agent is still working: stop it first");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    CheckpointFile *files;
    u32 n = checkpoints_files(c, index, scratch.arena, &files), restored = 0;
    bool complete = checkpoints_complete(c, index);
    for (u32 i = 0; i < n; i++) restored += agent_restore_file(app, &files[i]);
    checkpoints_drop_from(c, index);
    app_set_status(app,
                   complete ? "restored %u files as they were before that message"
                            : "restored %u files; some were too large to keep",
                   restored);
    scratch_end(scratch);
    app->dirty = true;
}

// --- for tests --------------------------------------------------------------------------------

bool agent_context_query(App *app, Str name, Str arg, Arena *arena, Str *out) {
    UNUSED(arg);
    if (str_eq(name, S("agent.profile"))) {
        *out = str_dup(arena, str_from_cstr(profile(app)->id));
    } else if (str_eq(name, S("agent.own-rules"))) {
        *out = str_fmt(arena, "%u", agent_default_rule_count(app));
    } else if (str_eq(name, S("agent.checkpoints"))) {
        Checkpoints *c = points_of(app, agent_shown_thread(app), false);
        u32 *notes, n = c ? checkpoints_notes(c, arena, &notes) : 0;
        Str list = S("");
        for (u32 i = 0; i < n; i++)
            list = str_fmt(arena, "%.*s%s%u", STR_ARG(list), i ? "," : "", notes[i] + 1);
        *out = list;
    } else {
        return false;
    }
    return true;
}

void agent_context_shutdown(App *app) {
    struct AgentContext *cx = agent_context_of(app);
    UNUSED(app);
    for (u32 i = 0; i < FETCHES_MAX; i++) fetch_free(&cx->fetches[i]);
    cx->asking = 0;
    for (usize i = 0; i < cx->threads.len; i++) checkpoints_free(cx->threads.items[i].points);
    array_free(&cx->threads);
    choices_clear(app);
    array_free(&cx->choices);
    if (cx->rules_arena) arena_free(cx->rules_arena);
    cx->rules_arena = NULL;
    cx->rules_prompt = S("");
    cx->rules_ns = 0;
}
