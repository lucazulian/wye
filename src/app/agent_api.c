// What the rest of the application asks of agent threads (agent.h): queries for tests and
// scripts, threads for the control socket, a thread about a review, the plan written in
// plan mode, delegation, checkpoints and the threads' browsers.
#include "app/agent.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// --- queries, for tests and scripts -------------------------------------------------------------

bool agent_starting(App *app) {
    Agent *a = app->agent;
    if (!a || !a->acp) return false;
    // One that waits for the person to say how to sign in is not on its way anywhere.
    if (acp_auth_busy(a->acp)) return true;
    return acp_state(a->acp) == ACP_STARTING && !acp_needs_auth(a->acp);
}

bool agent_mcp_starting(App *app) {
    Agent *a = app->agent;
    for (u32 i = 0; a && i < a->server_count; i++)
        if (mcp_state(a->servers[i]) == MCP_STARTING) return true;
    return false;
}

bool agent_changing(App *app) {
    Agent *a = app->agent;
    return a && a->acp && acp_changing(a->acp);
}

bool agent_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error) {
    Agent *a = app->agent;
#define IS(literal) str_eq(name, S(literal))
    u32 k = a->current;
    // "agent.last:2": of the second thread rather than of the one shown.
    usize colon = str_find_char(name, ':');
    if (colon != STR_NPOS) {
        arg = str_sub(name, colon + 1, name.len);
        name = str_sub(name, 0, colon);
    } else {
        arg = S("");
    }
    if (arg.len) {
        u32 n = 0;
        for (usize i = 0; i < arg.len; i++) {
            if (arg.ptr[i] < '0' || arg.ptr[i] > '9' || n > 100000) {
                n = 0;
                break;
            }
            n = n * 10 + (u32)(arg.ptr[i] - '0');
        }
        if (!n || n > a->slots.len) {
            *error = str_fmt(arena, "%.*s: there is no thread %.*s", STR_ARG(name), STR_ARG(arg));
            return false;
        }
        k = n - 1;
    }
    Slot s = agent_slot_at(a, k);
    if (IS("agent.threads")) {
        *out = str_fmt(arena, "%zu", a->slots.len);
    } else if (IS("agent.thread")) {
        char title[96];
        agent_slot_title(&s, title, sizeof title);
        *out = str_dup(arena, str_from_cstr(title));
    } else if (IS("agent.state")) {
        *out = str_dup(arena, str_from_cstr(thread_state_name(agent_slot_state(&s))));
    } else if (IS("agent.states")) {
        Str list = S("");
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot t = agent_slot_at(a, i);
            list = str_fmt(arena, "%.*s%s%s%s", STR_ARG(list), i ? "," : "",
                           i == a->current ? "*" : "", thread_state_name(agent_slot_state(&t)));
        }
        *out = list;
    } else if (IS("agent.attention")) {
        u32 count = 0;
        for (u32 i = 0; i < a->slots.len; i++) {
            Slot t = agent_slot_at(a, i);
            count += thread_state_wants_person(agent_slot_state(&t));
        }
        *out = str_fmt(arena, "%u", count);
    } else if (IS("agent.draft")) {
        *out = agent_slot_draft(a, k, &s, arena);
    } else if (IS("agent.transcript")) {
        const Transcript *t = agent_slot_transcript(&s);
        *out = t ? transcript_markdown(t, arena) : S("");
    } else if (IS("agent.last")) {
        const Transcript *t = agent_slot_transcript(&s);
        *out = S("");
        for (usize i = t ? t->notes.len : 0; i-- > 0;)
            if (t->notes.items[i].kind == NOTE_ASSISTANT) {
                *out = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                            t->notes.items[i].text.len});
                break;
            }
    } else if (IS("agent.shown")) {
        // The last answer as the panel lays it out: in a thread about a review, its cards.
        const Transcript *t = agent_slot_transcript(&s);
        *out = S("");
        for (usize i = t ? t->notes.len : 0; i-- > 0;)
            if (t->notes.items[i].kind == NOTE_ASSISTANT) {
                Str text = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                                t->notes.items[i].text.len});
                const ThreadMeta *m = agent_meta_at(a, k);
                *out = m->review[0] ? review_agent_markdown(app, m->id, (u32)i, text, false, arena)
                                    : text;
                break;
            }
    } else if (IS("agent.attached")) {
        Str list = S("");
        for (usize i = 0; i < a->attached.len; i++)
            list = str_fmt(arena, "%.*s%s%s", STR_ARG(list), i ? "," : "",
                           a->attached.items[i].name ? a->attached.items[i].name : "");
        *out = list;
    } else if (IS("agent.images")) {
        // The pictures drawn in the conversation shown, as of its last frame.
        Str list = S("");
        usize root_len = app->root ? strlen(app->root) : 0;
        for (usize i = 0; i < a->rows.len; i++) {
            const Row *row = &a->rows.items[i];
            if (!row->image || row->image_row) continue;
            Str path = str_from_cstr(row->image);
            if (root_len && path.len > root_len && !strncmp(row->image, app->root, root_len) &&
                path.ptr[root_len] == '/')
                path = str_sub(path, root_len + 1, path.len);
            list = str_fmt(arena, "%.*s%s%.*s", STR_ARG(list), list.len ? "," : "", STR_ARG(path));
        }
        *out = list;
    } else if (IS("agent.cards")) {
        // The cards of attached files in the conversation shown: "name: detail" for each.
        Str list = S("");
        for (usize i = 0; i < a->rows.len; i++) {
            const Row *row = &a->rows.items[i];
            if (!row->card || row->card_row) continue;
            list = str_fmt(arena, "%.*s%s%.*s: %.*s", STR_ARG(list), list.len ? "," : "",
                           STR_ARG(row->card->name), STR_ARG(row->card->detail));
        }
        *out = list;
    } else if (IS("agent.attached-text")) {
        // What the attachments add in front of the next message, as it goes to the agent.
        Str all = S("");
        for (usize i = 0; i < a->attached.len; i++)
            all = str_fmt(arena, "%.*s%s", STR_ARG(all), a->attached.items[i].block);
        *out = all;
    } else if (IS("agent.rules")) {
        // The rules file Wye Agent quotes in the thread's folder; "" for none.
        *out = str_dup(
            arena, str_from_cstr(agent_rules_shown(app, s.meta.root[0] ? s.meta.root : app->root)));
    } else if (IS("agent.toggles")) {
        // The on/off controls under the message box, in their order: "Name=on:icon" for one
        // shown as an icon, ":text" for one shown by its name.
        Str list = S("");
        u32 n = 0;
        const AcpOption *opts = a->chosen >= 0 && a->acp ? acp_options(a->acp, &n) : NULL;
        for (u32 i = 0; i < MIN(n, ACP_MAX_OPTIONS); i++) {
            int on = agent_toggle_on(&opts[i]);
            if (on < 0) continue;
            list = str_fmt(arena, "%.*s%s=%s:%s,", STR_ARG(list), opts[i].name,
                           opts[i].choices.current == on ? "on" : "off",
                           agent_toggle_icon(opts[i].id, opts[i].name) >= 0 ? "icon" : "text");
        }
        *out = str_fmt(arena, "%.*sFollow=%s:%s", STR_ARG(list), a->following ? "on" : "off",
                       agent_toggle_icon("follow", "Follow") >= 0 ? "icon" : "text");
    } else if (IS("agent.times")) {
        // The marks of time on screen as of the last frame, from the top.
        Str list = S("");
        u32 order[STAMPS_SHOWN];
        agent_stamps_in_order(a, order);
        for (u32 i = 0; i < a->stamps_shown; i++)
            list =
                str_fmt(arena, "%.*s%s%s", STR_ARG(list), i ? " | " : "", a->stamp_text[order[i]]);
        *out = list;
    } else if (IS("agent.following")) {
        *out = a->following ? S("true") : S("false");
    } else if (IS("agent.mark") || IS("agent.tint") || IS("agent.label")) {
        // Of the file in front: the lines where an agent last was in it, from 1, as "3-5";
        // how much of their tint is left, in hundredths; and the label drawn at them.
        Tab *t = app_text_tab(app);
        AgentMark mark;
        bool shown = agent_mark_of(app, t ? t->od : NULL, &mark);
        if (IS("agent.tint"))
            *out = str_fmt(arena, "%d", (int)roundf(mark.tint * 100));
        else if (IS("agent.label"))
            *out = str_dup(arena, str_from_cstr(mark.label));
        else
            *out = shown ? str_fmt(arena, "%u-%u", mark.first + 1, mark.last + 1) : S("");
    } else if (IS("agent.mode")) {
        *out = str_dup(arena, str_from_cstr(tool_mode_name(agent_thread_mode(app, &s.meta))));
    } else if (IS("agent.undo")) {
        // The change of the agent's settings that can be taken back, as the conversation says it.
        const Transcript *t = agent_slot_transcript(&s);
        Str what, before;
        *out = S("");
        if (t && transcript_last_change(t, &what, &before))
            *out = str_dup(arena, (Str){(const char *)array_last(&t->notes).text.items,
                                        array_last(&t->notes).text.len});
    } else if (IS("agent.model")) {
        // What the selector under the field names; "" while there is none to agent_choose.
        const AcpModels *m = s.chosen >= 0 && s.acp ? acp_models(s.acp) : NULL;
        *out = S("");
        if (m && m->current >= 0 && (u32)m->current < m->count)
            *out = str_dup(arena, str_from_cstr(m->items[m->current].name));
        else if (s.chosen < 0)
            *out = str_dup(arena, str_from_cstr(s.config_model));
    } else if (IS("agent.commands")) {
        *out = str_dup(
            arena, str_from_cstr(a->trusted ? (a->sandbox ? "confined" : "not confined") : "none"));
    } else if (IS("agent.branch")) {
        // Its worktree's branch, or that of the worktree its agent made; "" in the project's.
        char branch[160];
        const char *folder;
        bool project =
            agent_thread_where(app, &s.meta, branch, sizeof branch, &folder) == WHERE_PROJECT;
        *out = str_dup(arena, project ? S("") : str_from_cstr(branch));
    } else if (IS("agent.folder")) {
        *out = str_dup(arena, str_from_cstr(s.meta.seen[0]   ? s.meta.seen
                                            : s.meta.root[0] ? s.meta.root
                                                             : app->root));
    } else if (IS("agent.where")) {
        // What the panel says of where the thread works, under its message box.
        char text[1400];
        agent_where_text(app, &s.meta, text, sizeof text);
        *out = str_dup(arena, str_from_cstr(text));
    } else if (IS("agent.where-label")) {
        *out = str_dup(arena, str_from_cstr(a->where_label));
    } else if (IS("agent.tip")) {
        // The small box over a control or a tab under the pointer, as of the last frame.
        *out = str_dup(arena, str_from_cstr(a->tip_shown));
    } else if (IS("agent.changes")) {
        // The files whose changes this thread proposed, relative to its folder, sorted.
        const char *root = s.meta.root[0] ? s.meta.root : app->root;
        usize n = strlen(root);
        Str list = S("");
        // A deletion is "path (deleted)", a new name "path -> new".
        for (usize i = 0; i < a->changes.len; i++) {
            const Change *c = &a->changes.items[i];
            if (strcmp(c->thread, s.meta.id) || strncmp(c->path, root, n) || c->path[n] != '/')
                continue;
            const char *to =
                c->to && !strncmp(c->to, root, n) && c->to[n] == '/' ? c->to + n + 1 : c->to;
            list =
                str_fmt(arena, "%.*s%s%s%s%s", STR_ARG(list), list.len ? "," : "", c->path + n + 1,
                        c->deleting ? " (deleted)"
                        : to        ? " -> "
                                    : "",
                        to ? to : "");
        }
        *out = list;
    } else if (IS("agent.plan")) {
        *out = str_dup(arena, str_from_cstr(s.meta.plan.text ? s.meta.plan.text : ""));
    } else if (IS("agent.plan_version")) {
        *out = str_fmt(arena, "%u", s.meta.plan.version);
    } else if (IS("agent.plan_approved")) {
        *out = str_fmt(arena, "%u", s.meta.plan.approved);
    } else if (IS("agent.plan_comments")) {
        // Each comment as "STEP:TEXT", STEP from 1, "all" for the whole plan, "earlier" for a
        // step of an earlier version; one per line.
        Str list = S("");
        for (u32 i = 0; i < s.meta.plan.comments.len; i++) {
            i64 step = agent_plan_comment_step(&s.meta.plan, i);
            char where[24];
            if (step == AGENT_PLAN_WHOLE)
                snprintf(where, sizeof where, "all");
            else if (step < 0)
                snprintf(where, sizeof where, "earlier");
            else
                snprintf(where, sizeof where, "%lld", (long long)step + 1);
            list = str_fmt(arena, "%.*s%s%s:%s", STR_ARG(list), i ? "\n" : "", where,
                           s.meta.plan.comments.items[i].text);
        }
        *out = list;
    } else if (IS("agent.parent")) {
        // The title of the thread that delegated this one; "" for none.
        i32 parent = agent_slot_of(a, str_from_cstr(s.meta.parent));
        char title[96] = "";
        if (parent >= 0) {
            Slot p = agent_slot_at(a, (u32)parent);
            agent_slot_title(&p, title, sizeof title);
        } else if (s.meta.parent[0]) {
            snprintf(title, sizeof title, "(closed)");
        }
        *out = str_dup(arena, str_from_cstr(title));
    } else if (IS("agent.delegations")) {
        *out = str_fmt(arena, "%zu", a->delegations.len);
    } else if (IS("agent.compacted") || IS("agent.summary")) {
        const AiConversation *c = s.chosen < 0 && s.thread ? ai_agent_conversation(s.thread) : NULL;
        *out = IS("agent.compacted")
                   ? str_fmt(arena, "%zu", c ? c->summarised : 0)
                   : str_dup(arena, str_from_cstr(c && c->summary ? c->summary : ""));
    } else if (IS("agent.usage")) {
        char usage[160];
        agent_usage_text(a, usage, sizeof usage);
        *out = str_dup(arena, str_from_cstr(usage));
    } else if (IS("agent.queued")) {
        const MessageQueue *q = agent_slot_queue(&s);
        *out = str_fmt(arena, "%zu", q ? q->items.len : 0);
    } else if (IS("agent.pins")) {
        // The pinned messages, as the places of their notes in the conversation: "2,5".
        const Transcript *t = agent_slot_transcript(&s);
        Str list = S("");
        for (usize i = 0; t && i < t->notes.len; i++)
            if (t->notes.items[i].pinned)
                list = str_fmt(arena, "%.*s%s%zu", STR_ARG(list), list.len ? "," : "", i + 1);
        *out = list;
    } else if (IS("agent.kept") || IS("agent.closed")) {
        ThreadSummary *list;
        u32 n = a->threads_dir ? thread_list(a->threads_dir, arena, &list) : 0, closed = 0;
        for (u32 i = 0; i < n; i++) closed += list[i].archived;
        *out = str_fmt(arena, "%u", IS("agent.kept") ? n : closed);
    } else {
        *error = str_fmt(arena, "unknown query \"%.*s\"", STR_ARG(name));
        return false;
    }
    return true;
#undef IS
}

// --- threads for the control socket (control.c)
// ---------------------------------------------------

i32 agent_slot_of(Agent *a, Str id) {
    for (u32 k = 0; k < a->slots.len; k++)
        if (id.len && str_eq(str_from_cstr(agent_meta_at(a, k)->id), id)) return (i32)k;
    return -1;
}

Str agent_threads_json(App *app, Arena *arena) {
    Agent *a = app->agent;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (u32 k = 0; k < a->slots.len; k++) {
        Slot s = agent_slot_at(a, k);
        char title[96];
        agent_slot_title(&s, title, sizeof title);
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_str(&w, str_from_cstr(s.meta.id));
        json_key(&w, "title");
        json_write_str(&w, str_from_cstr(title));
        json_key(&w, "state");
        json_write_str(&w, s.meta.making ? S("working")
                                         : str_from_cstr(thread_state_name(agent_slot_state(&s))));
        json_key(&w, "agent");
        json_write_str(&w, s.chosen >= 0 ? str_from_cstr(agent_slot_agent_name(a, &s))
                                         : S("Wye Agent"));
        json_key(&w, "mode");
        json_write_str(&w, str_from_cstr(tool_mode_name(agent_thread_mode(app, &s.meta))));
        // Its worktree's branch and folder, or those of the worktree its agent made.
        char branch[160];
        const char *folder;
        WhereKind where = agent_thread_where(app, &s.meta, branch, sizeof branch, &folder);
        json_key(&w, "branch");
        json_write_str(&w, s.meta.making || where == WHERE_PROJECT ? S("") : str_from_cstr(branch));
        json_key(&w, "folder");
        json_write_str(&w, str_from_cstr(where == WHERE_SEEN ? folder
                                         : s.meta.root[0]    ? s.meta.root
                                                             : app->root));
        json_key(&w, "shown");
        json_write_bool(&w, k == a->current);
        json_end_object(&w);
    }
    json_end_array(&w);
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

bool agent_thread_new(App *app, Str agent, Str worktree, Str prompt, char *id_out, Arena *arena,
                      Str *error) {
    Agent *a = app->agent;
    int wanted = -2; // -2: what the thread shown talks to
    if (agent.len && (str_eq(agent, S("wye")) || str_eq(agent, S("Wye Agent")))) wanted = -1;
    for (u32 i = 0; agent.len && wanted == -2 && i < a->externals.len; i++)
        if (str_eq(agent, str_from_cstr(a->externals.items[i].name))) wanted = (int)i;
    if (agent.len && wanted == -2) {
        *error = str_fmt(arena, "no agent is called \"%.*s\"", STR_ARG(agent));
        return false;
    }
    if (worktree.len && app->no_project) {
        *error = S("no project is open: a worktree is made from its repository");
        return false;
    }
    if (worktree.len)
        agent_worktree_named(app, NULL, worktree);
    else
        agent_slot_new(app);
    if (wanted != -2 && wanted != a->chosen) {
        acp_stop(a->acp);
        a->acp = NULL;
        a->chosen = wanted;
        if (wanted >= 0 && !a->meta.making) agent_start_external(app);
    }
    memcpy(id_out, a->meta.id, sizeof a->meta.id);
    if (prompt.len) {
        if (a->meta.making) {
            a->meta.start_prompt = strndup(prompt.ptr, prompt.len);
            return true;
        }
        return agent_thread_send(app, str_from_cstr(a->meta.id), prompt, arena, error);
    }
    return true;
}

bool agent_thread_send(App *app, Str id, Str text, Arena *arena, Str *error) {
    return agent_thread_send_shown(app, id, text, S(""), arena, error);
}

bool agent_thread_send_shown(App *app, Str id, Str text, Str shown, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) {
        *error = str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id));
        return false;
    }
    if (!str_trim(text).len) {
        *error = S("the message is empty");
        return false;
    }
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    if (m->making) {
        *error = S("its worktree is still being made");
        return false;
    }
    // An external agent that has not started is started as the thread shown.
    Slot peek = agent_slot_at(a, (u32)k);
    if (peek.chosen >= 0 && !peek.acp) {
        agent_slot_switch(app, (u32)k);
        m = agent_meta_at(a, (u32)k); // the thread shown keeps its own elsewhere
    }
    bool current = (u32)k == a->current;
    Slot *s = current ? NULL : &a->slots.items[k];
    int agent_chosen = current ? a->chosen : s->chosen;
    agent_thread_scan(app, m);
    if (m->review[0]) {
        Slot now = agent_slot_at(a, (u32)k);
        text = review_agent_wrap(app, m->review, agent_slot_transcript(&now), text, arena);
    }
    bool sent;
    if (agent_chosen >= 0) {
        if (current) agent_start_external(app);
        AcpAgent *acp = current ? a->acp : s->acp;
        if (!acp) {
            *error = str_fmt(arena, "%s is not ready yet",
                             agent_installing(a) ? agent_installing(a) : "the agent");
            return false;
        }
        sent = acp_prompt(acp, text, shown);
    } else {
        AiAgent **thread = current ? &a->thread : &s->thread;
        AiConfig **config = current ? &a->thread_config : &s->thread_config;
        const char *why = current ? agent_unusable(a) : NULL;
        if (why) {
            *error = str_dup(arena, str_from_cstr(why));
            return false;
        }
        if (!*thread)
            *thread = agent_new_ai_thread(app, config, current ? NULL : s->config_model,
                                          agent_meta_env(app, m));
        sent = ai_agent_send(*thread, text, shown);
    }
    if (!sent) *error = S("the agent cannot be asked now (its queue may be full)");
    if (sent && current) a->follow = true;
    if (sent) a->asked_now = true;
    if (sent && current && a->follow_always) agent_follow_set(app, true);
    app->dirty = true;
    return sent;
}

int agent_thread_state(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) return -1;
    Slot s = agent_slot_at(a, (u32)k);
    return s.meta.making ? THREAD_WORKING : (int)agent_slot_state(&s);
}

bool agent_thread_text(App *app, Str id, bool whole, Arena *arena, Str *out) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) return false;
    Slot s = agent_slot_at(a, (u32)k);
    const Transcript *t = agent_slot_transcript(&s);
    *out = S("");
    if (whole) {
        if (t) *out = transcript_markdown(t, arena);
        return true;
    }
    for (usize i = t ? t->notes.len : 0; i-- > 0;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT || t->notes.items[i].kind == NOTE_ERROR) {
            *out = str_dup(arena, (Str){(const char *)t->notes.items[i].text.items,
                                        t->notes.items[i].text.len});
            break;
        }
    return true;
}

// A unified diff of one file, three lines of context around each change. A file agent_renamed (`to`
// not empty) has git's two lines for it first; a file deleted goes to /dev/null.
static Str unified(Arena *arena, Str path, Str to, Str old_text, Str new_text, bool created,
                   bool deleted) {
    Str moved =
        to.len ? str_fmt(arena, "rename from %.*s\nrename to %.*s\n", STR_ARG(path), STR_ARG(to))
               : S("");
    DiffHunks hunks = {0};
    diff_lines(old_text, new_text, &hunks);
    if (!hunks.len) return moved;
    u32 old_n = 0, new_n = 0;
    Str *olds = NULL, *news = NULL;
    for (int side = 0; side < 2; side++) {
        Str text = side ? new_text : old_text;
        u32 n = 0;
        for (usize i = 0; i < text.len; i++) n += text.ptr[i] == '\n';
        if (text.len && text.ptr[text.len - 1] != '\n') n++;
        Str *lines = arena_alloc_n(arena, Str, n + 1);
        u32 k = 0;
        for (usize at = 0; at < text.len && k < n;) {
            usize eol = at;
            while (eol < text.len && text.ptr[eol] != '\n') eol++;
            lines[k++] = str_sub(text, at, eol);
            at = eol + 1;
        }
        if (side)
            news = lines, new_n = n;
        else
            olds = lines, old_n = n;
    }
    Str target = to.len ? to : path;
    Str out = str_fmt(arena, "%.*s--- %s%.*s\n+++ %s%.*s\n", STR_ARG(moved),
                      created ? "/dev/null" : "a/", created ? 0 : (int)path.len, path.ptr,
                      deleted ? "/dev/null" : "b/", deleted ? 0 : (int)target.len, target.ptr);
    const u32 ctx = 3;
    for (usize h = 0; h < hunks.len;) {
        // Hunks closer than twice the context go together.
        usize last = h;
        while (last + 1 < hunks.len &&
               hunks.items[last + 1].old_start <=
                   hunks.items[last].old_start + hunks.items[last].old_count + 2 * ctx)
            last++;
        DiffHunk first = hunks.items[h], end = hunks.items[last];
        u32 os = first.old_start > ctx ? first.old_start - ctx : 0;
        u32 ns = first.new_start - (first.old_start - os);
        u32 oe = MIN(end.old_start + end.old_count + ctx, old_n);
        u32 ne = end.new_start + end.new_count + (oe - (end.old_start + end.old_count));
        out = str_fmt(arena, "%.*s@@ -%u,%u +%u,%u @@\n", STR_ARG(out), os + (oe > os), oe - os,
                      ns + (ne > ns), ne - ns);
        u32 o = os;
        for (usize k = h; k <= last; k++) {
            DiffHunk d = hunks.items[k];
            for (; o < d.old_start; o++)
                out = str_fmt(arena, "%.*s %.*s\n", STR_ARG(out), STR_ARG(olds[o]));
            for (u32 i = 0; i < d.old_count; i++)
                out = str_fmt(arena, "%.*s-%.*s\n", STR_ARG(out), STR_ARG(olds[d.old_start + i]));
            for (u32 i = 0; i < d.new_count; i++)
                out = str_fmt(arena, "%.*s+%.*s\n", STR_ARG(out), STR_ARG(news[d.new_start + i]));
            o = d.old_start + d.old_count;
        }
        for (; o < oe; o++) out = str_fmt(arena, "%.*s %.*s\n", STR_ARG(out), STR_ARG(olds[o]));
        h = last + 1;
    }
    array_free(&hunks);
    return out;
}

bool agent_thread_diff(App *app, Str id, Arena *arena, Str *out) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) return false;
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    const char *root = m->root[0] ? m->root : app->root;
    usize n = strlen(root);
    *out = S("");
    for (usize i = 0; i < a->changes.len; i++) {
        const Change *c = &a->changes.items[i];
        if (strcmp(c->thread, m->id) != 0) continue;
        OpenDoc *od = app_find_doc(app, c->path);
        if (!od) continue;
        Str path = str_from_cstr(c->path), to = str_from_cstr(c->to ? c->to : "");
        if (!strncmp(c->path, root, n) && c->path[n] == '/') path = str_sub(path, n + 1, path.len);
        if (c->to && !strncmp(c->to, root, n) && c->to[n] == '/') to = str_sub(to, n + 1, to.len);
        // A deletion removes what is on disk, whatever was proposed for it before.
        Str now = c->deleting ? S("") : rope_to_str(buf_text(od->doc->buf), arena);
        *out = str_concat(
            arena, *out,
            unified(arena, path, to, str_from_cstr(c->base), now, c->created, c->deleting));
    }
    return true;
}

bool agent_thread_show(App *app, Str id) {
    i32 k = agent_slot_of(app->agent, id);
    if (k < 0) return false;
    agent_slot_switch(app, (u32)k);
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app->dirty = true;
    return true;
}

bool agent_thread_stop(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) return false;
    if ((u32)k == a->current) {
        agent_stop(app);
    } else {
        Slot *s = &a->slots.items[k];
        if (s->thread) ai_agent_stop(s->thread);
        if (s->acp) acp_cancel(s->acp);
    }
    return true;
}

bool agent_thread_answer(App *app, Str id, bool allow, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    if (k < 0) {
        *error = str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id));
        return false;
    }
    Slot s = agent_slot_at(a, (u32)k);
    if (!agent_slot_asking(&s)) {
        *error = S("the thread asks nothing");
        return false;
    }
    if ((u32)k == a->current && a->asking && app->win->picker.open) picker_close(app);
    if ((u32)k == a->current) a->asking = false;
    if (s.chosen < 0) {
        ai_agent_answer(s.thread, ai_agent_question(s.thread)->request, allow);
        return true;
    }
    const AcpQuestion *q = acp_question(s.acp);
    const char *pick = NULL;
    for (u32 i = 0; i < q->count && !pick; i++)
        if (!strncmp(q->options[i].kind, allow ? "allow" : "reject", allow ? 5 : 6))
            pick = q->options[i].id;
    acp_answer(s.acp, pick);
    return true;
}

bool agent_thread_set_mode(App *app, Str id, Str mode, Arena *arena, Str *error) {
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, id);
    ToolMode m;
    if (k < 0 || !tool_mode_parse(mode, &m)) {
        *error = k < 0 ? str_fmt(arena, "no open thread has the id %.*s", STR_ARG(id))
                       : S("a mode is ask, auto or plan");
        return false;
    }
    ThreadMeta *meta = agent_meta_at(a, (u32)k);
    snprintf(meta->mode, sizeof meta->mode, "%s", tool_mode_name(m));
    agent_env_apply(app, meta);
    return true;
}

// --- a thread about a review (review_agent.c) -------------------------------------------------

// The last thread opened about a review, if one is open.
static i32 review_slot(Agent *a, const char *spec) {
    i32 found = -1;
    for (u32 k = 0; a && k < a->slots.len; k++)
        if (!strcmp(agent_meta_at(a, k)->review, spec)) found = (i32)k;
    return found;
}

bool agent_find_review_thread(App *app, const char *spec, char *id_out) {
    Agent *a = app->agent;
    i32 k = review_slot(a, spec);
    if (k < 0) return false;
    memcpy(id_out, agent_meta_at(a, (u32)k)->id, sizeof a->meta.id);
    return true;
}

bool agent_review_thread(App *app, const char *spec, bool create, char *id_out) {
    Agent *a = app->agent;
    if (!a) return false;
    i32 found = review_slot(a, spec);
    if (found < 0 && !create) return false;
    if (found < 0) {
        // A thread of its own, which only reads: nothing of the project is changed or run.
        const Transcript *t = agent_transcript(a);
        bool empty = (!t || !t->notes.len) && !a->meta.review[0] && !a->meta.root[0] &&
                     !buf_len(a->input_buf) && !a->attached.len;
        if (!empty) agent_slot_new(app);
        snprintf(a->meta.review, sizeof a->meta.review, "%s", spec);
        snprintf(a->meta.mode, sizeof a->meta.mode, "%s", tool_mode_name(TOOL_MODE_PLAN));
        a->meta.proposals[0] = 0;
        agent_env_apply(app, &a->meta);
        char name[64];
        snprintf(name, sizeof name, "Review: %.50s", spec);
        snprintf(a->thread_name, sizeof a->thread_name, "%s", name);
        found = (i32)a->current;
    } else {
        agent_slot_switch(app, (u32)found);
    }
    memcpy(id_out, a->meta.id, sizeof a->meta.id);
    app_show_side(app, SIDE_AGENT);
    app->dirty = true;
    return true;
}

const Transcript *agent_thread_transcript(App *app, Str id, bool *working) {
    Agent *a = app->agent;
    i32 k = a ? agent_slot_of(a, id) : -1;
    if (k < 0) return NULL;
    Slot s = agent_slot_at(a, (u32)k);
    if (working) *working = agent_slot_busy(&s);
    const Transcript *t = agent_slot_transcript(&s);
    // A thread read back from disk has its agent_transcript in its meta, here in the copy `s`,
    // which is gone on return: the slot's own is the one to give.
    if (t == &s.meta.history) t = &agent_meta_at(a, (u32)k)->history;
    return t;
}

char *agent_thread_proposals(App *app, Str id, usize *cap) {
    Agent *a = app->agent;
    i32 k = a ? agent_slot_of(a, id) : -1;
    if (k < 0) return NULL;
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    *cap = sizeof m->proposals;
    return m->proposals;
}

// --- the plan written in plan mode (ai/agent_plan.h) ------------------------------------------

// write_plan of the thread whose tools these are: the plan is kept with it, shown under the
// call that wrote it.
const char *agent_thread_plan_write(void *user, Str plan) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    i32 k = agent_slot_of(a, str_from_cstr(ctx->id));
    if (k < 0) return "the thread is gone";
    Slot s = agent_slot_at(a, (u32)k);
    const Transcript *t = agent_slot_transcript(&s);
    // The call's note was added just before it started: the last one of write_plan.
    Str call = S("");
    for (usize i = t ? t->notes.len : 0; i-- > 0 && !call.len;) {
        const Note *n = &t->notes.items[i];
        if (n->kind == NOTE_TOOL && n->text.len >= 10 && !memcmp(n->text.items, "write_plan", 10))
            call = str_from_cstr(n->id);
    }
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    const char *why = NULL;
    if (!agent_plan_write(&m->plan, plan, call, &why)) return why;
    m->plan_revision++;
    app->dirty = true;
    return NULL;
}

// Whether the plan of the thread shown takes comments and a verdict now: the newest version,
// not carried out yet, and nothing under way.
bool agent_plan_open_now(App *app, bool working) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    return p->text && p->approved != p->version && !working && a->chosen < 0;
}

// Why the plan of the thread shown cannot take a comment or a verdict now; NULL when it can.
static const char *plan_closed(App *app) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    if (!p->text || a->chosen >= 0)
        return "this thread has no plan: Wye Agent writes one in plan mode";
    if (p->approved == p->version) return "this plan was approved already";
    if (agent_busy(a)) return "the agent is at work: wait for it, or stop it";
    return NULL;
}

void agent_plan_verdict(App *app, AgentPlanVerdict verdict) {
    Agent *a = app->agent;
    AgentPlan *p = &a->meta.plan;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    if (verdict == PLAN_VERDICT_REVISE && !p->comments.len) {
        app_set_status(app, "comment on the plan first: Revise sends the comments");
        return;
    }
    if (verdict == PLAN_VERDICT_DELEGATE && !agent_delegation_offered(app, &a->meta)) {
        app_set_status(app, "this thread cannot delegate (ai.max_delegates, or it was delegated)");
        return;
    }
    // Carried out: the thread leaves plan mode for the default, as Plan Mode On/Off does.
    if (verdict != PLAN_VERDICT_REVISE && agent_thread_mode(app, &a->meta) == TOOL_MODE_PLAN)
        agent_mode_set(
            app, (ToolMode)(a->default_mode == TOOL_MODE_PLAN ? TOOL_MODE_ASK : a->default_mode));
    ArenaMark scratch = scratch_begin(NULL);
    Str message = agent_plan_feedback(p, scratch.arena, verdict);
    Str why = S("");
    if (agent_thread_send(app, str_from_cstr(a->meta.id), message, scratch.arena, &why)) {
        agent_plan_sent(p, verdict);
        a->meta.plan_revision++;
        app_set_status(app, "%s",
                       verdict == PLAN_VERDICT_REVISE ? "the plan goes back with your comments"
                       : verdict == PLAN_VERDICT_DELEGATE
                           ? "the plan is carried out, its independent steps in threads"
                           : "the plan is carried out");
    } else {
        app_set_status(app, "%.*s", STR_ARG(why));
    }
    scratch_end(scratch);
    app->dirty = true;
}

static void plan_commented(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Agent *a = app->agent;
    const char *closed = plan_closed(app), *why = NULL;
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    if (!agent_plan_comment(&a->meta.plan, a->plan_step, text, &why)) {
        app_set_status(app, "%s", why);
        return;
    }
    a->meta.plan_revision++;
    app->dirty = true;
}

// A comment on step `step` (from 0) or on AGENT_PLAN_WHOLE, asked for in the picker's field.
static void plan_comment_on(App *app, u32 step) {
    Agent *a = app->agent;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    Str plan = str_from_cstr(a->meta.plan.text);
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    if (step != AGENT_PLAN_WHOLE && step >= n) {
        app_set_status(app, "the plan has no step %u", step + 1);
        return;
    }
    char title[300];
    if (step == AGENT_PLAN_WHOLE)
        snprintf(title, sizeof title, "Comment on the whole plan");
    else
        snprintf(title, sizeof title, "Comment on step %u: %.*s", step + 1,
                 STR_ARG(agent_plan_step_title(plan, steps[step])));
    a->plan_step = step;
    picker_open(app, PICK_INPUT, title, plan_commented);
}

static void plan_step_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    plan_comment_on(app, (u32)item->ref);
}

// agent-plan-comment: the step first, from a list, then the comment.
void agent_plan_comment_choose(App *app) {
    Agent *a = app->agent;
    const char *closed = plan_closed(app);
    if (closed) {
        app_set_status(app, "%s", closed);
        return;
    }
    Str plan = str_from_cstr(a->meta.plan.text);
    AgentPlanStep steps[AGENT_PLAN_STEPS_MAX];
    u32 n = agent_plan_steps(plan, steps, AGENT_PLAN_STEPS_MAX);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%u. %.*s", i + 1,
                 STR_ARG(agent_plan_step_title(plan, steps[i])));
        array_push(&app->win->picker.all, item);
    }
    PickItem whole = {.ref = AGENT_PLAN_WHOLE};
    snprintf(whole.label, sizeof whole.label, "The whole plan");
    array_push(&app->win->picker.all, whole);
    picker_open_list(app, "Comment on which step of the plan...", plan_step_chosen);
}

static bool refuse_plan_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "a plan is commented on in the agent panel, not edited");
    return false;
}

// The plan of the thread shown as a document of its own, read as Markdown (its diagrams drawn).
// A tab of the same version already open is shown again.
void agent_plan_open(App *app) {
    Agent *a = app->agent;
    const AgentPlan *p = &a->meta.plan;
    if (!p->text || a->chosen >= 0) {
        app_set_status(app, "this thread has no plan: Wye Agent writes one in plan mode");
        return;
    }
    char name[96], title[160];
    Slot s = agent_live(a);
    agent_slot_title(&s, name, sizeof name);
    snprintf(title, sizeof title, "Plan %u: %s", p->version, name);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->path || !od->title || strcmp(od->title, title) != 0 || !od->views) continue;
        Tab *shown = app_doc_tab(app, od, false, false);
        if (shown) {
            app_reveal_tab(app, shown);
            app->win->focus = FOCUS_EDITOR;
            return;
        }
    }
    OpenDoc *od = app_add_revision(app, str_from_cstr(p->text), title, "plan.md");
    buf_set_edit_filter(od->doc->buf, refuse_plan_edit, app);
    Tab *t = app_show_doc(app, od);
    if (t && t->kind == TAB_TEXT) markdown_toggle(app, t);
    app->win->focus = FOCUS_EDITOR;
}

// A link of the plan's card: "comment:N", "comment:all", "remove:K", "revise", "proceed",
// "delegate" or "open".
void agent_plan_link(App *app, Str what) {
    Agent *a = app->agent;
    if (str_eq(what, S("open"))) {
        agent_plan_open(app);
    } else if (str_eq(what, S("proceed"))) {
        agent_plan_verdict(app, PLAN_VERDICT_PROCEED);
    } else if (str_eq(what, S("delegate"))) {
        agent_plan_verdict(app, PLAN_VERDICT_DELEGATE);
    } else if (str_eq(what, S("revise"))) {
        agent_plan_verdict(app, PLAN_VERDICT_REVISE);
    } else if (str_eq(what, S("comment:all"))) {
        plan_comment_on(app, AGENT_PLAN_WHOLE);
    } else if (str_starts_with(what, S("comment:")) || str_starts_with(what, S("remove:"))) {
        bool remove = what.ptr[0] == 'r';
        Str number = str_sub(what, remove ? 7 : 8, what.len);
        u32 n = 0;
        for (usize i = 0; i < number.len && i < 6 && number.ptr[i] >= '0' && number.ptr[i] <= '9';
             i++)
            n = n * 10 + (u32)(number.ptr[i] - '0');
        if (!n) return;
        if (!remove) {
            plan_comment_on(app, n - 1);
        } else if (!plan_closed(app) && agent_plan_uncomment(&a->meta.plan, n - 1)) {
            a->meta.plan_revision++;
            app->dirty = true;
        }
    }
}

// --- delegation (the delegate tool) -----------------------------------------------------------

bool agent_delegation_offered(App *app, const ThreadMeta *m) {
    return app->agent->max_delegates > 0 && !m->parent[0];
}

static Delegation *delegation_of(Agent *a, u64 handle, usize *index) {
    for (usize i = 0; a && i < a->delegations.len; i++)
        if (a->delegations.items[i].handle == handle) {
            if (index) *index = i;
            return &a->delegations.items[i];
        }
    return NULL;
}

void agent_delegation_remove(Agent *a, usize i) {
    free(a->delegations.items[i].task);
    array_remove(&a->delegations, i);
}

u64 agent_delegate_start(void *user, const ToolDelegation *d, const char **error) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    u32 at_work = 0;
    for (usize i = 0; i < a->delegations.len; i++)
        at_work += !strcmp(a->delegations.items[i].parent, ctx->id) &&
                   a->delegations.items[i].phase != DELEGATION_CANCELLED;
    if (at_work >= a->max_delegates) {
        *error = "as many delegated threads as ai.max_delegates allows are at work: wait for their "
                 "results, then delegate again or do it yourself";
        return 0;
    }
    if (d->worktree.len && app->no_project) {
        *error = "no project is open: a worktree is made from its repository";
        return 0;
    }
    Delegation dl = {.handle = ++a->delegation_handles, .mode = d->mode};
    memcpy(dl.parent, ctx->id, sizeof dl.parent);
    snprintf(dl.title, sizeof dl.title, "%.*s", STR_ARG(d->title));
    snprintf(dl.worktree, sizeof dl.worktree, "%.*s", STR_ARG(d->worktree));
    dl.task = strndup(d->task.ptr, d->task.len);
    ASSERT(dl.task);
    array_push(&a->delegations, dl);
    app->dirty = true;
    return dl.handle;
}

// What the delegated thread said last, for the model of the thread that asked.
static Str delegation_result(App *app, const Delegation *dl, const Slot *s, Arena *arena,
                             bool *is_error) {
    Agent *a = app->agent;
    const Transcript *t = agent_slot_transcript(s);
    const Note *last = t && t->notes.len ? &array_last(&t->notes) : NULL;
    Str said = S("");
    for (usize i = t ? t->notes.len : 0; i-- > 0 && !said.len;)
        if (t->notes.items[i].kind == NOTE_ASSISTANT)
            said = (Str){(const char *)t->notes.items[i].text.items, t->notes.items[i].text.len};
    *is_error = true;
    if (!last)
        return str_fmt(arena,
                       "The thread \"%s\" did not start: its worktree could not be made, or its "
                       "message could not be sent.",
                       dl->title);
    Str text = {(const char *)last->text.items, last->text.len};
    if (last->kind == NOTE_ERROR)
        return str_fmt(arena, "The thread \"%s\" failed: %.*s", dl->title, STR_ARG(text));
    if (last->kind == NOTE_INFO && str_eq(text, S("Stopped.")))
        return str_fmt(arena, "The person stopped the thread \"%s\" before it finished.",
                       dl->title);
    *is_error = false;
    Str out = str_fmt(arena, "The thread \"%s\" finished.", dl->title);
    if (s->meta.worktree[0])
        out = str_fmt(arena, "%.*s It worked in its own worktree, %s, on the branch %s.",
                      STR_ARG(out), s->meta.root, s->meta.branch);
    const char *root = s->meta.root[0] ? s->meta.root : app->root;
    usize n = strlen(root);
    Str files = S("");
    for (usize i = 0; i < a->changes.len; i++) {
        const Change *c = &a->changes.items[i];
        if (strcmp(c->thread, s->meta.id) != 0) continue;
        const char *path =
            !strncmp(c->path, root, n) && c->path[n] == '/' ? c->path + n + 1 : c->path;
        files = str_fmt(arena, "%.*s%s%s", STR_ARG(files), files.len ? ", " : "", path);
    }
    if (files.len)
        out = str_fmt(arena,
                      "%.*s It proposed changes to %.*s, which the person reviews: they are not "
                      "saved yet.",
                      STR_ARG(out), STR_ARG(files));
    return str_fmt(arena, "%.*s\n\nIts last answer:\n\n%.*s", STR_ARG(out),
                   STR_ARG(said.len ? said : S("(none)")));
}

bool agent_delegate_poll(void *user, u64 handle, Arena *arena, Str *result, bool *is_error) {
    ThreadCtx *ctx = user;
    App *app = ctx->app;
    Agent *a = app->agent;
    usize index;
    Delegation *dl = delegation_of(a, handle, &index);
    if (!dl) {
        *result = S("The delegated thread was lost.");
        *is_error = true;
        return true;
    }
    if (dl->phase == DELEGATION_ASKED) return false;
    if (dl->error[0]) {
        *result =
            str_fmt(arena, "The thread \"%s\" could not be started: %s", dl->title, dl->error);
        *is_error = true;
        agent_delegation_remove(a, index);
        return true;
    }
    i32 k = agent_slot_of(a, str_from_cstr(dl->child));
    if (k < 0) {
        *result =
            str_fmt(arena, "The person closed the thread \"%s\" before it finished.", dl->title);
        *is_error = true;
        agent_delegation_remove(a, index);
        return true;
    }
    Slot s = agent_slot_at(a, (u32)k);
    if (s.meta.making || agent_slot_busy(&s) || agent_slot_asking(&s)) return false;
    *result = delegation_result(app, dl, &s, arena, is_error);
    agent_delegation_remove(a, index);
    return true;
}

void agent_delegate_cancel(void *user, u64 handle) {
    ThreadCtx *ctx = user;
    Agent *a = ctx->app->agent;
    usize index;
    Delegation *dl = delegation_of(a, handle, &index);
    if (!dl) return;
    if (dl->phase == DELEGATION_ASKED)
        agent_delegation_remove(a, index); // never made
    else
        dl->phase = DELEGATION_CANCELLED; // its turn stops at the next tick
}

// Makes the threads asked for and stops those given up, outside any agent's poll.
void agent_delegations_tick(App *app) {
    Agent *a = app->agent;
    for (usize i = 0; i < a->delegations.len;) {
        Delegation *dl = &a->delegations.items[i];
        if (dl->phase == DELEGATION_CANCELLED) {
            if (dl->child[0]) agent_thread_stop(app, str_from_cstr(dl->child));
            agent_delegation_remove(a, i);
            continue;
        }
        if (dl->phase == DELEGATION_ASKED) {
            dl->phase = DELEGATION_RUNNING;
            i32 parent = agent_slot_of(a, str_from_cstr(dl->parent));
            if (parent < 0) {
                snprintf(dl->error, sizeof dl->error, "the thread that asked is gone");
                i++;
                continue;
            }
            Slot like = agent_slot_at(a, (u32)parent);
            like.chosen = -1; // Wye Agent, with the model of the thread that asked
            u32 k = dl->worktree[0] ? agent_worktree_slot(app, str_from_cstr(dl->worktree), &like)
                                    : agent_slot_add(a, &like);
            dl = &a->delegations.items[i];
            Slot *s = &a->slots.items[k];
            snprintf(s->name, sizeof s->name, "%s", dl->title);
            memcpy(s->meta.parent, dl->parent, sizeof s->meta.parent);
            snprintf(s->meta.mode, sizeof s->meta.mode, "%s", tool_mode_name((ToolMode)dl->mode));
            memcpy(dl->child, s->meta.id, sizeof dl->child);
            if (s->meta.making) {
                s->meta.start_prompt = strdup(dl->task);
                ASSERT(s->meta.start_prompt);
            } else {
                ArenaMark scratch = scratch_begin(NULL);
                Str why = S("");
                if (!agent_thread_send(app, str_from_cstr(dl->child), str_from_cstr(dl->task),
                                       scratch.arena, &why))
                    snprintf(dl->error, sizeof dl->error, "%.*s", STR_ARG(why));
                scratch_end(scratch);
            }
            app->dirty = true;
        }
        i++;
    }
}

Str agent_last_answer(App *app, Arena *arena) {
    const Transcript *t = app->agent ? agent_transcript(app->agent) : NULL;
    for (usize i = t ? t->notes.len : 0; i-- > 0;) {
        const Note *n = &t->notes.items[i];
        if (n->kind == NOTE_ASSISTANT)
            return str_dup(arena, (Str){(const char *)n->text.items, n->text.len});
    }
    return S("");
}

void agent_focus_field(App *app) {
    app_show_side(app, SIDE_AGENT);
    app->win->focus = FOCUS_AGENT;
    app->dirty = true;
}

// --- checkpoints (agent_context.c keeps them) ------------------------------------------------

const char *agent_shown_thread(App *app) {
    return app->agent ? app->agent->meta.id : "";
}

bool agent_menu_user_note(App *app, u32 *note) {
    Agent *a = app->agent;
    const Transcript *t = a ? agent_transcript(a) : NULL;
    if (!t) return false;
    u32 n = a->menu_note;
    a->menu_note = 0;
    if (n && n - 1 < t->notes.len && t->notes.items[n - 1].kind == NOTE_USER) {
        *note = n - 1;
        return true;
    }
    for (usize i = t->notes.len; i-- > 0;)
        if (t->notes.items[i].kind == NOTE_USER) {
            *note = (u32)i;
            return true;
        }
    return false;
}

bool agent_restore_file(App *app, const CheckpointFile *f) {
    Agent *a = app->agent;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, f->path);
    OpenDoc *od = app_find_doc(app, path);
    if (!od && os_file_info(path).exists) od = app_load_doc(app, path);
    Change *c = agent_change_for(a, path);
    if (!od || od->multi || od->title) {
        scratch_end(scratch);
        return !f->existed; // a file made since and already gone: nothing to put back
    }
    u32 at, end;
    if (agent_set_text(app, od, f->existed ? f->text : S(""), &at, &end))
        agent_mark_written(app, od, at, end);
    if (c) {
        c->deleting = f->deleting;
        free(c->to);
        c->to = f->to.len ? strndup(f->to.ptr, f->to.len) : NULL;
        a->review_stale = true;
    }
    app->dirty = true;
    scratch_end(scratch);
    return true;
}

// --- the threads' browsers (agent_browser.c) ---------------------------------------------------

const ToolEnv *agent_thread_env(App *app, Str id) {
    Agent *a = app->agent;
    i32 k = a ? agent_slot_of(a, id) : -1;
    if (k < 0) return NULL;
    ThreadMeta *m = agent_meta_at(a, (u32)k);
    ToolEnv *env = agent_meta_env(app, m);
    agent_env_apply(app, m);
    return env;
}

u32 agent_browser_threads(App *app, AgentBrowserThread *out, u32 cap) {
    Agent *a = app->agent;
    u32 n = 0;
    for (u32 k = 0; a && k < a->slots.len && n < cap; k++) {
        ThreadMeta *m = agent_meta_at(a, k);
        Browser *b = m->web ? web_thread_browser_peek(m->web->thread) : NULL;
        if (!b) continue;
        Slot s = agent_slot_at(a, k);
        AgentBrowserThread *t = &out[n++];
        *t = (AgentBrowserThread){.browser = b,
                                  .current = k == a->current,
                                  .working = agent_slot_busy(&s),
                                  .dir = m->web->browser_dir};
        snprintf(t->id, sizeof t->id, "%s", m->id);
        agent_slot_title(&s, t->title, sizeof t->title);
    }
    return n;
}

void agent_browser_close_of(App *app, const char *id) {
    ThreadMeta *m = app->agent ? agent_meta_of_id(app->agent, id) : NULL;
    if (m && m->web) web_thread_browser_close(m->web->thread);
}

void agent_browser_note(App *app, const char *id, Str text) {
    Agent *a = app->agent;
    for (u32 k = 0; a && k < a->slots.len; k++) {
        if (strcmp(agent_meta_at(a, k)->id, id) != 0) continue;
        Slot s = agent_slot_at(a, k);
        if (s.thread) {
            ai_agent_note(s.thread, text);
        } else if (s.acp) {
            Transcript *t = acp_transcript(s.acp);
            transcript_add(t, NOTE_INFO, text);
            t->revision++;
        }
        app->dirty = true;
    }
}

const char *agent_current_thread(App *app) {
    return app->agent ? app->agent->meta.id : "";
}

bool agent_following(App *app) {
    return app->agent && app->agent->following;
}