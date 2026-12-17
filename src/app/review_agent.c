// Talking with the agent about the review open: a thread of the agent panel per review base,
// whose first message carries what is compared and the diff; the comments the agent proposes
// (ai/proposal.h) become cards in the panel, with Accept, Discuss, Dismiss, and proposals
// waiting under their lines in the review. What became of each proposal is kept with the
// thread, as "N:a:NOTE,N:d:NOTE": accepted or dismissed at that note of the transcript; a
// proposal written again after it waits again.
#include "app/app.h"
#include "ai/agent.h"
#include "ai/proposal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The proposals of one thread, read from its transcript again when it changes.
typedef struct BlockId {
    u32 note, number;
} BlockId;

struct ReviewAgent {
    Arena *arena;
    char thread[64];
    u64 revision; // of the transcript read
    u32 notes;    // how many notes it had
    bool read;
    ProposalList list;
    Array(BlockId) blocks; // every block, in order, and the proposal it is
    u64 marks;             // moves with every Accept, Dismiss...: the cards change
};

static struct ReviewAgent *review_agent_of(App *app) {
    if (!app->review_agent) {
        app->review_agent = calloc(1, sizeof *app->review_agent);
        ASSERT(app->review_agent);
    }
    return app->review_agent;
}

static void forget(App *app) {
    struct ReviewAgent *ra = review_agent_of(app);
    if (ra->arena) arena_clear(ra->arena);
    ra->read = false;
    ra->list.count = 0;
    array_clear(&ra->blocks);
}

// The proposals of a thread, read again when its transcript moved. NULL for no such thread.
static ProposalList *proposals_of(App *app, const char *thread) {
    struct ReviewAgent *ra = review_agent_of(app);
    bool working = false;
    const Transcript *t = agent_thread_transcript(app, str_from_cstr(thread), &working);
    if (!t) return NULL;
    if (ra->read && !strcmp(ra->thread, thread) && ra->revision == t->revision &&
        ra->notes == t->notes.len)
        return &ra->list;
    if (!ra->arena) ra->arena = arena_new(KB(64));
    forget(app);
    snprintf(ra->thread, sizeof ra->thread, "%s", thread);
    ra->revision = t->revision;
    ra->notes = (u32)t->notes.len;
    ra->read = true;
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        if (n->kind != NOTE_ASSISTANT || !n->text.len) continue;
        // A copy: the note's buffer moves while an answer streams.
        Str said = str_dup(ra->arena, (Str){(const char *)n->text.items, n->text.len});
        ProposalPart *parts;
        u32 count = proposal_split(ra->arena, said, &parts);
        u32 blocks = 0;
        for (u32 k = 0; k < count; k++) blocks += parts[k].kind == PROPOSAL_BLOCK;
        u32 *ids = arena_alloc_n(ra->arena, u32, blocks + 1);
        proposal_collect(&ra->list, parts, count, (u32)i, ids);
        for (u32 k = 0; k < blocks; k++) array_push(&ra->blocks, ((BlockId){(u32)i, ids[k]}));
    }
    return &ra->list;
}

static ProposalItem *item_of(ProposalList *list, u32 number) {
    if (!list || !number || number > list->count) return NULL;
    return &list->items[number - 1];
}

// --- what became of each proposal -----------------------------------------------------------

typedef enum { PENDING, ACCEPTED, DISMISSED } State;

// The state of proposal `number` as written last version `note`.
static State state_of(const char *marks, u32 number, u32 note) {
    State state = PENDING;
    for (const char *p = marks; p && *p;) {
        char *end;
        unsigned long n = strtoul(p, &end, 10);
        char kind = *end == ':' ? end[1] : 0;
        unsigned long at = kind && end[2] == ':' ? strtoul(end + 3, &end, 10) : 0;
        if (n == number && (kind == 'a' || kind == 'd'))
            state = at >= note ? (kind == 'a' ? ACCEPTED : DISMISSED) : PENDING;
        const char *comma = strchr(p, ',');
        p = comma ? comma + 1 : NULL;
    }
    return state;
}

// Records a state for `number`, in place of the one it had. False when it does not fit.
static bool set_state(char *marks, usize cap, u32 number, State state, u32 note) {
    char kept[1024];
    usize len = 0;
    kept[0] = 0;
    for (const char *p = marks; *p;) {
        const char *comma = strchr(p, ',');
        usize n = comma ? (usize)(comma - p) : strlen(p);
        if (strtoul(p, NULL, 10) != number && n && len + n + 2 < sizeof kept) {
            if (len) kept[len++] = ',';
            memcpy(kept + len, p, n);
            len += n;
            kept[len] = 0;
        }
        p = comma ? comma + 1 : p + n;
    }
    if (state != PENDING)
        len += (usize)snprintf(kept + len, sizeof kept - len, "%s%u:%c:%u", len ? "," : "", number,
                               state == ACCEPTED ? 'a' : 'd', note);
    if (len >= cap || len >= sizeof kept) return false;
    memcpy(marks, kept, len + 1);
    return true;
}

static State item_state(App *app, const char *thread, const ProposalItem *it) {
    usize cap = 0;
    const char *marks = agent_thread_proposals(app, str_from_cstr(thread), &cap);
    return state_of(marks, it->number, it->note);
}

static bool mark(App *app, const char *thread, const ProposalItem *it, State state) {
    struct ReviewAgent *ra = review_agent_of(app);
    usize cap = 0;
    char *marks = agent_thread_proposals(app, str_from_cstr(thread), &cap);
    if (!marks || !set_state(marks, cap, it->number, state, it->note)) return false;
    ra->marks++;
    app->dirty = true;
    return true;
}

// --- the conversation ------------------------------------------------------------------------

Str review_agent_wrap(App *app, const char *spec, const Transcript *t, Str text, Arena *arena) {
    for (usize i = 0; t && i < t->notes.len; i++)
        if (t->notes.items[i].kind == NOTE_USER) return text;
    char pull[32], checks[96], title[240];
    bool is_pull = hosting_review_bar(app, spec, pull, sizeof pull, checks, sizeof checks);
    Str about = S("");
    if (is_pull && hosting_review_title(app, spec, title, sizeof title)) {
        Str name = str_from_cstr(title);
        if (str_starts_with(name, S("Review: "))) name = str_sub(name, 8, name.len);
        Str body = str_trim(hosting_review_body(app, spec));
        about = str_fmt(arena, "The pull request is %.*s.%s%.*s\n\n", STR_ARG(name),
                        body.len ? " Its description:\n\n" : "", STR_ARG(body));
    }
    Str context;
    const char *open = review_spec(app);
    if (open && !strcmp(open, spec)) {
        bool cut = false;
        context = review_agent_context(app, arena, KB(200), &cut);
    } else {
        context = str_fmt(arena,
                          "(The review of %s is not open in Wye: what it compares is not "
                          "attached. Ask the person to open it.)\n",
                          spec);
    }
    return str_fmt(arena, "%s\n\n%.*s%.*s\nThe person asks:\n\n%.*s", proposal_brief(is_pull),
                   STR_ARG(about), STR_ARG(context), STR_ARG(text));
}

u64 review_agent_revision(App *app) {
    struct ReviewAgent *ra = review_agent_of(app);
    UNUSED(app);
    return ra->marks;
}

// Text as the lines of a quote.
static void quote(Arena *arena, Str *out, Str text) {
    while (text.len) {
        usize nl = str_find(text, S("\n"));
        Str line = nl == STR_NPOS ? text : str_sub(text, 0, nl);
        *out = str_fmt(arena, "%.*s>%s%.*s\n", STR_ARG(*out), line.len ? " " : "", STR_ARG(line));
        text = nl == STR_NPOS ? S("") : str_sub(text, nl + 1, text.len);
    }
}

static Str card(App *app, const char *thread, const ProposalItem *it, const Proposal *as_written,
                bool latest, Arena *arena) {
    Str where = proposal_where(arena, as_written);
    Str out = str_fmt(arena, "> **Proposal %u** \xc2\xb7 %.*s", it->number, STR_ARG(where));
    if (!latest) return str_fmt(arena, "%.*s \xe2\x80\x94 *written again below*\n", STR_ARG(out));
    State state = item_state(app, thread, it);
    if (state == ACCEPTED)
        out = str_fmt(arena, "%.*s \xe2\x80\x94 *%s*", STR_ARG(out),
                      it->p.summary ? "used as the summary" : "accepted");
    else if (state == DISMISSED)
        return str_fmt(
            arena, "%.*s \xe2\x80\x94 *dismissed* \xc2\xb7 [Restore](wye-proposal:restore:%u)\n",
            STR_ARG(out), it->number);
    out = str_fmt(arena, "%.*s\n>\n", STR_ARG(out));
    quote(arena, &out, as_written->text);
    out = str_fmt(arena, "%.*s>\n> ", STR_ARG(out));
    u32 n = it->number;
    if (state == PENDING)
        out =
            it->p.summary
                ? str_fmt(arena, "%.*s[Use as summary](wye-proposal:summary:%u) \xc2\xb7 ",
                          STR_ARG(out), n)
                : str_fmt(arena, "%.*s[Accept](wye-proposal:accept:%u) \xc2\xb7 ", STR_ARG(out), n);
    out = str_fmt(arena, "%.*s[Discuss](wye-proposal:discuss:%u) \xc2\xb7 ", STR_ARG(out), n);
    if (state == PENDING)
        out = str_fmt(arena, "%.*s[Dismiss](wye-proposal:dismiss:%u) \xc2\xb7 ", STR_ARG(out), n);
    return str_fmt(arena, "%.*s[Copy](wye-proposal:copy:%u)\n", STR_ARG(out), n);
}

Str review_agent_markdown(App *app, const char *thread, u32 note, Str text, bool streaming,
                          Arena *arena) {
    struct ReviewAgent *ra = review_agent_of(app);
    if (str_find(text, S("<wye-")) == STR_NPOS) return text;
    ProposalList *list = proposals_of(app, thread);
    ProposalPart *parts;
    u32 count = proposal_split(arena, text, &parts);
    // The blocks of this note, in order, and which of all blocks the first of them is.
    u32 first = 0;
    while (first < ra->blocks.len && ra->blocks.items[first].note < note) first++;
    Str out = S("");
    u32 block = first;
    for (u32 k = 0; k < count; k++) {
        const ProposalPart *part = &parts[k];
        if (part->kind == PROPOSAL_TEXT) {
            out = str_fmt(arena, "%.*s%.*s", STR_ARG(out), STR_ARG(part->text));
            continue;
        }
        if (part->kind == PROPOSAL_UNFINISHED) {
            out = streaming
                      ? str_fmt(arena, "%.*s\n\n*Writing a proposal\xe2\x80\xa6*\n", STR_ARG(out))
                      : str_fmt(arena, "%.*s%.*s", STR_ARG(out), STR_ARG(part->text));
            continue;
        }
        u32 number = 0;
        bool latest = true;
        if (block < ra->blocks.len && ra->blocks.items[block].note == note) {
            number = ra->blocks.items[block].number;
            for (usize b = block + 1; number && b < ra->blocks.len; b++)
                if (ra->blocks.items[b].number == number) latest = false;
        }
        block++;
        const ProposalItem *it = item_of(list, number);
        if (!it) { // more proposals than are kept: the block as written
            out = str_fmt(arena, "%.*s%.*s", STR_ARG(out), STR_ARG(part->text));
            continue;
        }
        out = str_fmt(arena, "%.*s\n\n%.*s\n", STR_ARG(out),
                      STR_ARG(card(app, thread, it, &part->p, latest, arena)));
    }
    return out;
}

// --- what the person does with a proposal ----------------------------------------------------

static ReviewProposal as_review(const ProposalItem *it) {
    return (ReviewProposal){.number = it->number,
                            .path = it->p.path,
                            .left = it->p.left,
                            .first = it->p.first,
                            .last = it->p.last,
                            .text = it->p.text,
                            .rewritten = it->rewritten};
}

static void verb(App *app, const char *spec, const char *thread, Str what, u32 number) {
    ProposalList *list = proposals_of(app, thread);
    ProposalItem *it = item_of(list, number);
    if (!it) {
        app_set_status(app, "there is no proposal %u", number);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str where = proposal_where(scratch.arena, &it->p);
    const char *open = review_spec(app);
    if (str_eq(what, S("accept"))) {
        Str why = S("");
        if (it->p.summary) {
            verb(app, spec, thread, S("summary"), number);
        } else if (!open || strcmp(open, spec) != 0) {
            app_set_status(app, "open the review of %s to accept proposal %u", spec, number);
        } else {
            ReviewProposal p = as_review(it);
            if (review_accept_proposal(app, &p, scratch.arena, &why)) {
                mark(app, thread, it, ACCEPTED);
                app_set_status(app, "proposal %u is now a comment on %.*s", number, STR_ARG(where));
            } else {
                clipboard_set(it->p.text);
                app_set_status(app, "proposal %u was not added: %.*s; its text is copied", number,
                               STR_ARG(why));
            }
        }
    } else if (str_eq(what, S("summary"))) {
        if (hosting_set_summary(app, spec, it->p.text)) {
            mark(app, thread, it, ACCEPTED);
            app_set_status(app, "proposal %u is the summary Submit Review proposes", number);
        } else {
            clipboard_set(it->p.text);
            mark(app, thread, it, ACCEPTED);
            app_set_status(app, "proposal %u is copied: the review is not of a pull request",
                           number);
        }
    } else if (str_eq(what, S("dismiss"))) {
        mark(app, thread, it, DISMISSED);
    } else if (str_eq(what, S("restore"))) {
        mark(app, thread, it, PENDING);
    } else if (str_eq(what, S("copy"))) {
        clipboard_set(it->p.text);
        app_set_status(app, "proposal %u is copied", number);
    } else if (str_eq(what, S("discuss"))) {
        mark(app, thread, it, PENDING);
        char id[64];
        if (agent_review_thread(app, spec, false, id)) {
            Str name = str_fmt(scratch.arena, "About proposal %u", number);
            Str block = str_fmt(scratch.arena,
                                "About proposal %u, on %.*s, which now reads:\n\n%.*s\n\nThe "
                                "person says: ",
                                number, STR_ARG(where), STR_ARG(it->p.text));
            agent_attach_text(app, name, block);
            agent_focus_field(app);
        }
    } else {
        app_set_status(app, "unknown proposal action %.*s", STR_ARG(what));
    }
    scratch_end(scratch);
}

// "VERB:N" into its parts.
static bool parse_verb(Str s, Str *what, u32 *number) {
    usize colon = str_find(s, S(":"));
    if (colon == STR_NPOS || colon + 1 >= s.len || s.len - colon > 8) return false;
    *what = str_sub(s, 0, colon);
    u32 n = 0;
    for (usize i = colon + 1; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        n = n * 10 + (u32)(s.ptr[i] - '0');
    }
    *number = n;
    return n > 0;
}

void review_agent_link(App *app, const char *spec, const char *thread, Str href) {
    Str what;
    u32 number;
    if (!str_starts_with(href, S("wye-proposal:")) ||
        !parse_verb(str_sub(href, 13, href.len), &what, &number))
        return;
    verb(app, spec, thread, what, number);
    app->dirty = true;
}

bool review_agent_proposal_action(App *app, const char *name) {
    Str s = str_from_cstr(name);
    if (!str_starts_with(s, S("review-proposal-"))) return false;
    Str what;
    u32 number;
    const char *spec = review_spec(app);
    char thread[64];
    if (!parse_verb(str_sub(s, 16, s.len), &what, &number) || !spec ||
        !agent_find_review_thread(app, spec, thread)) {
        app_set_status(app, "no proposal of the agent is open");
        return true;
    }
    verb(app, spec, thread, what, number);
    app->dirty = true;
    return true;
}

void review_agent_tick(App *app) {
    const char *spec = review_spec(app);
    if (!spec) return;
    static ReviewProposal waiting[PROPOSALS_MAX];
    u32 count = 0;
    char thread[64];
    ProposalList *list =
        agent_find_review_thread(app, spec, thread) ? proposals_of(app, thread) : NULL;
    for (u32 i = 0; list && i < list->count; i++) {
        const ProposalItem *it = &list->items[i];
        if (it->p.summary || item_state(app, thread, it) != PENDING) continue;
        waiting[count++] = as_review(it);
    }
    review_set_proposals(app, spec, waiting, count);
}

// --- actions ---------------------------------------------------------------------------------

bool review_agent_enabled(App *app, const char *action) {
    if (!app->agent || !review_spec(app)) return false;
    if (str_ends_with(str_from_cstr(action), S("-proposal"))) return review_proposal_here(app) > 0;
    if (!strcmp(action, "review-explain") || !strcmp(action, "review-ask") ||
        !strcmp(action, "review-agent-review-selection")) {
        Tab *t = app_active_tab(app);
        return t && t->od && t->od->review;
    }
    return true;
}

static void ask(App *app, const char *spec, Str text, Str shown) {
    char id[64];
    if (!agent_review_thread(app, spec, true, id)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str error = S("");
    if (!agent_thread_send_shown(app, str_from_cstr(id), text, shown, scratch.arena, &error))
        app_set_status(app, "the agent was not asked: %.*s", STR_ARG(error));
    scratch_end(scratch);
}

void act_review_agent(App *app, int what, int b) {
    app->dirty = true;
    const char *spec = review_spec(app);
    if (!app->agent) {
        app_set_status(app, "the agent is off (ai settings)");
        return;
    }
    if (!spec) {
        app_set_status(app, "open a review first (review-open)");
        return;
    }
    char id[64];
    ArenaMark scratch = scratch_begin(NULL);
    switch (what) {
    case REVIEW_AGENT_OPEN:
        if (agent_review_thread(app, spec, true, id)) agent_focus_field(app);
        break;
    case REVIEW_AGENT_REVIEW:
        ask(app, spec,
            S("Review these changes. Propose a comment for each problem worth raising, on its "
              "lines, and the summary of the review. Say nothing about what is fine."),
            S("Review these changes"));
        break;
    case REVIEW_AGENT_EXPLAIN:
        ask(app, spec, S("Explain what these changes do and why, file by file."),
            S("Explain these changes"));
        break;
    case REVIEW_AGENT_PROPOSAL: {
        static const char *const k_verbs[] = {"accept", "discuss", "dismiss"};
        u32 number = review_proposal_here(app);
        char thread[64];
        if (!number || b < 0 || b > 2 || !agent_find_review_thread(app, spec, thread)) {
            app_set_status(app, "put the cursor on a proposal of the agent in the review");
            break;
        }
        verb(app, spec, thread, str_from_cstr(k_verbs[b]), number);
        break;
    }
    case REVIEW_AGENT_EXPLAIN_SELECTION:
    case REVIEW_AGENT_ASK_SELECTION:
    case REVIEW_AGENT_REVIEW_SELECTION: {
        Str where, lines;
        if (!review_selection(app, scratch.arena, &where, &lines)) {
            app_set_status(app, "put the cursor in the review first");
            break;
        }
        // From the box of a comment being written: what is written there is the question, and
        // the box closes without adding a comment.
        Str draft = review_comment_draft(app, scratch.arena);
        review_comment_drop(app);
        if (what == REVIEW_AGENT_EXPLAIN_SELECTION) {
            Str text =
                str_fmt(scratch.arena, "Explain what this part of the change does: %.*s\n\n%.*s",
                        STR_ARG(where), STR_ARG(lines));
            ask(app, spec, text, str_fmt(scratch.arena, "Explain %.*s", STR_ARG(where)));
        } else if (what == REVIEW_AGENT_REVIEW_SELECTION) {
            Str text = str_fmt(scratch.arena,
                               "Review this part of the change: %.*s\n\nPropose a comment for "
                               "each problem worth raising in it, on its lines. Say nothing "
                               "about what is fine.\n\n%.*s",
                               STR_ARG(where), STR_ARG(lines));
            ask(app, spec, text, str_fmt(scratch.arena, "Review %.*s", STR_ARG(where)));
        } else if (draft.len) {
            Str text = str_fmt(scratch.arena, "About %.*s:\n\n%.*s\nThe person asks: %.*s",
                               STR_ARG(where), STR_ARG(lines), STR_ARG(draft));
            ask(app, spec, text,
                str_fmt(scratch.arena, "About %.*s: %.*s", STR_ARG(where), STR_ARG(draft)));
        } else if (agent_review_thread(app, spec, true, id)) {
            agent_attach_text(
                app, str_fmt(scratch.arena, "About %.*s", STR_ARG(where)),
                str_fmt(scratch.arena, "About %.*s:\n\n%.*s", STR_ARG(where), STR_ARG(lines)));
            agent_focus_field(app);
        }
        break;
    }
    }
    scratch_end(scratch);
}

void review_agent_shutdown(App *app) {
    struct ReviewAgent *ra = review_agent_of(app);
    if (ra->arena) arena_free(ra->arena);
    array_free(&ra->blocks);
    memset(ra, 0, sizeof *ra);
}
