#include "ai/proposal.h"

#include "base/utf8.h"

#include <string.h>

#define TAG_MAX 1024 // bytes of an opening tag, attributes included

typedef struct Kind {
    Str open, close;
    bool summary;
} Kind;

static const Kind k_kinds[] = {
    {{"<wye-comment", 12}, {"</wye-comment>", 14}, false},
    {{"<wye-summary", 12}, {"</wye-summary>", 14}, true},
};

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool parse_number(Str s, u32 *out) {
    if (!s.len || s.len > 7) return false;
    u32 n = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        n = n * 10 + (u32)(s.ptr[i] - '0');
    }
    if (n < 1 || n > PROPOSAL_LINE_MAX) return false;
    *out = n;
    return true;
}

// A path the review could name: not empty, bounded, UTF-8, no control characters.
static bool path_ok(Str s) {
    if (!s.len || s.len > PROPOSAL_PATH_MAX || !utf8_valid(s)) return false;
    for (usize i = 0; i < s.len; i++) // mutate: ignore (its closing quote comes next)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7f) return false;
    return true;
}

// The attributes between the name of the tag and its `>`: name="value" or name='value',
// apart by blanks. False for anything else, or a value given twice.
static bool parse_attributes(Str attrs, Proposal *p) {
    bool has_path = false, has_line = false, has_start = false, has_side = false, has_id = false;
    // The attributes are always followed by the tag's '>', which no test below takes for a
    // name, an '=' or a quote: reading it in place of stopping at the end changes nothing.
    u32 start = 0; // mutate: ignore (read only when given)
    usize i = 0;   // mutate: ignore (attributes start with a blank, or are empty)
    while (i < attrs.len) {
        if (is_space(attrs.ptr[i])) {
            i++;
            continue;
        }
        usize name_start = i;
        while (i < attrs.len && // mutate: ignore (the '>' after them)
               ((attrs.ptr[i] >= 'a' && attrs.ptr[i] <= 'z') || attrs.ptr[i] == '_'))
            i++;
        Str name = str_sub(attrs, name_start, i);
        if (!name.len || i >= attrs.len || attrs.ptr[i] != '=') // mutate: ignore (the '>')
            return false;
        i++;
        if (i >= attrs.len || (attrs.ptr[i] != '"' && attrs.ptr[i] != '\'')) // mutate: ignore
            return false;
        char quote = attrs.ptr[i++];
        usize value_start = i;
        while (i < attrs.len && attrs.ptr[i] != quote) i++; // mutate: ignore (the '>')
        if (i >= attrs.len) return false;
        Str value = str_sub(attrs, value_start, i);
        i++;
        if (str_eq(name, S("path"))) {
            if (has_path || !path_ok(value)) return false;
            p->path = value;
            has_path = true;
        } else if (str_eq(name, S("line"))) {
            if (has_line || !parse_number(value, &p->last)) return false;
            has_line = true;
        } else if (str_eq(name, S("start"))) {
            if (has_start || !parse_number(value, &start)) return false;
            has_start = true;
        } else if (str_eq(name, S("side"))) {
            if (has_side) return false;
            if (str_eq(value, S("left")))
                p->left = true;
            else if (!str_eq(value, S("right")))
                return false;
            has_side = true;
        } else if (str_eq(name, S("id"))) {
            if (has_id || !parse_number(value, &p->id)) return false;
            has_id = true;
        }
        // Other attributes are passed over: a model may add its own.
    }
    // A summary has no place: one given to it is not kept, as it would not be written again.
    if (p->summary) {
        *p = (Proposal){.summary = true, .id = p->id};
        return true;
    }
    if (!has_path || !has_line) return false;
    // A first line after the last one is taken as the last alone.
    p->first = has_start && start <= p->last ? start : p->last; // mutate: ignore (equal: same)
    return true;
}

// The first opening of a block at or after `from`, as one of k_kinds.
static usize next_open(Str s, usize from, const Kind **kind) {
    usize best = STR_NPOS;
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++) {
        usize at = str_find(str_sub(s, from, s.len), k_kinds[k].open);
        if (at == STR_NPOS) continue;
        at += from;
        if (at < best) { // mutate: ignore (two kinds never open at one place)
            best = at;
            *kind = &k_kinds[k];
        }
    }
    return best;
}

u32 proposal_split(Arena *arena, Str said, ProposalPart **out) {
    // Every block adds at most a block and the text after it.
    u32 cap = 1, n = 0;
    for (usize at = 0;;) {
        const Kind *kind = NULL;
        usize open = next_open(said, at, &kind);
        if (open == STR_NPOS) break;
        cap += 2; // mutate: ignore (more room is harmless)
        at = open + kind->open.len;
    }
    ProposalPart *parts = arena_alloc_n(arena, ProposalPart, cap);
    usize text_start = 0, at = 0;
    while (at < said.len) { // mutate: ignore (nothing opens at the end)
        const Kind *kind = NULL;
        usize open = next_open(said, at, &kind);
        if (open == STR_NPOS) break;
        usize name_end = open + kind->open.len;
        // The name must end here: "<wye-commentary" is no block.
        if (name_end < said.len && !is_space(said.ptr[name_end]) && said.ptr[name_end] != '>') {
            at = name_end;
            continue;
        }
        usize gt = str_find_char(str_sub(said, name_end, MIN(said.len, name_end + TAG_MAX)), '>');
        usize close = STR_NPOS;
        if (gt != STR_NPOS) {
            gt += name_end;
            close = str_find(str_sub(said, gt + 1, said.len), kind->close);
            if (close != STR_NPOS) close += gt + 1;
        }
        if (close == STR_NPOS) {
            // Never closed, or a tag too long to be one: still being written when it is the
            // last thing said, else text.
            if (gt == STR_NPOS && said.len - name_end >= TAG_MAX) {
                at = name_end;
                continue;
            }
            usize after = gt + 1; // mutate: ignore (nothing opens at the '>' or before it)
            if (gt != STR_NPOS && next_open(said, after, &kind) != STR_NPOS) {
                at = name_end;
                continue;
            }
            if (open > text_start)
                parts[n++] =
                    (ProposalPart){.kind = PROPOSAL_TEXT, .text = str_sub(said, text_start, open)};
            parts[n++] =
                (ProposalPart){.kind = PROPOSAL_UNFINISHED, .text = str_sub(said, open, said.len)};
            text_start = at = said.len;
            break;
        }
        // Another block opens before this one closes: this one was never closed, and is text.
        const Kind *inner = NULL;
        usize nested = next_open(said, gt + 1, &inner); // mutate: ignore, as above
        if (nested != STR_NPOS && nested < close) {     // mutate: ignore (an end is no opening)
            at = name_end;
            continue;
        }
        Proposal p = {.summary = kind->summary};
        Str body = str_trim(str_sub(said, gt + 1, close));
        usize end = close + kind->close.len;
        if (!parse_attributes(str_sub(said, name_end, gt), &p) || !body.len) {
            at = end;
            continue;
        }
        p.text = body;
        if (open > text_start)
            parts[n++] =
                (ProposalPart){.kind = PROPOSAL_TEXT, .text = str_sub(said, text_start, open)};
        parts[n++] = (ProposalPart){PROPOSAL_BLOCK, str_sub(said, open, end), p};
        text_start = at = end;
    }
    if (text_start < said.len)
        parts[n++] =
            (ProposalPart){.kind = PROPOSAL_TEXT, .text = str_sub(said, text_start, said.len)};
    ASSERT(n <= cap);
    *out = parts;
    return n;
}

u32 proposal_collect(ProposalList *list, const ProposalPart *parts, u32 n, u32 note, u32 *ids) {
    u32 blocks = 0;
    for (u32 i = 0; i < n; i++) {
        if (parts[i].kind != PROPOSAL_BLOCK) continue;
        const Proposal *p = &parts[i].p;
        u32 number = 0;
        if (p->id && p->id <= list->count && list->items[p->id - 1].p.summary == p->summary) {
            ProposalItem *it = &list->items[p->id - 1];
            it->p = *p;
            it->note = note;
            it->rewritten = true;
            number = p->id;
        } else if (list->count < PROPOSALS_MAX) {
            ProposalItem *it = &list->items[list->count++];
            *it = (ProposalItem){.p = *p, .number = list->count, .note = note};
            number = it->number;
        }
        if (ids) ids[blocks] = number;
        blocks++;
    }
    return blocks;
}

// The text is joined rather than printed: "%.*s" stops at a NUL, and a model's text is any bytes.
// The path cannot hold one (path_ok refuses control characters).
static Str format_block(Arena *arena, Str open, Str text, Str close) {
    return str_concat(arena, str_concat(arena, open, text), close);
}

Str proposal_format(Arena *arena, const Proposal *p) {
    if (p->summary)
        return format_block(arena,
                            p->id ? str_fmt(arena, "<wye-summary id=\"%u\">\n", p->id)
                                  : S("<wye-summary>\n"),
                            p->text, S("\n</wye-summary>"));
    Str attrs = str_fmt(arena, "path=\"%.*s\" line=\"%u\"", STR_ARG(p->path), p->last);
    if (p->first != p->last) attrs = str_fmt(arena, "%.*s start=\"%u\"", STR_ARG(attrs), p->first);
    if (p->left) attrs = str_fmt(arena, "%.*s side=\"left\"", STR_ARG(attrs));
    if (p->id) attrs = str_fmt(arena, "%.*s id=\"%u\"", STR_ARG(attrs), p->id);
    return format_block(arena, str_fmt(arena, "<wye-comment %.*s>\n", STR_ARG(attrs)), p->text,
                        S("\n</wye-comment>"));
}

Str proposal_where(Arena *arena, const Proposal *p) {
    if (p->summary) return S("the summary");
    Str lines = p->first == p->last
                    ? str_fmt(arena, "%.*s:%u", STR_ARG(p->path), p->last)
                    : str_fmt(arena, "%.*s:%u-%u", STR_ARG(p->path), p->first, p->last);
    return p->left ? str_fmt(arena, "%.*s (removed lines)", STR_ARG(lines)) : lines;
}

const char *proposal_brief(bool pull) {
    return pull ? "The person is reviewing a pull request in Wye and reads your answers beside "
                  "the diff. Be brief. Name code as path:line.\n\n"
                  "To propose a comment the person could leave on the pull request, write it as "
                  "a block of its own:\n\n<wye-comment path=\"src/file.c\" line=\"12\">\nThe "
                  "comment, in Markdown, as the person would post it.\n</wye-comment>\n\n"
                  "line is a line number of the file after the change and must be a line the "
                  "diff shows. For a removed line add side=\"left\" and give its old number. For "
                  "several lines add start=\"10\" (the first) and keep line as the last. To "
                  "propose the overall text of the review, write "
                  "<wye-summary>...</wye-summary>. Each block becomes a numbered proposal that "
                  "the person accepts, dismisses or discusses. When the person asks to change "
                  "proposal N, answer with the whole comment again in a block with id=\"N\". "
                  "Nothing is posted until the person accepts it and submits the review. Do not "
                  "change files, do not run anything and do not write to the hosting service: "
                  "you only read."
                : "The person is reviewing the changes of a branch in Wye and reads your "
                  "answers beside the diff. Be brief. Name code as path:line.\n\n"
                  "To propose a comment the person could leave on the code, write it as a block "
                  "of its own:\n\n<wye-comment path=\"src/file.c\" line=\"12\">\nThe comment, in "
                  "Markdown, as the person would write it.\n</wye-comment>\n\n"
                  "line is a line number of the file after the change and must be a line the "
                  "diff shows. For a removed line add side=\"left\" and give its old number. For "
                  "several lines add start=\"10\" (the first) and keep line as the last. To "
                  "propose the overall text of the review, write "
                  "<wye-summary>...</wye-summary>. Each block becomes a numbered proposal that "
                  "the person accepts, dismisses or discusses. When the person asks to change "
                  "proposal N, answer with the whole comment again in a block with id=\"N\". Do "
                  "not change files and do not run anything: you only read.";
}
