// Spoken commands, dictated text and the vocabulary hint.
//
// A command is read from the transcript normalised (lower case, words only): the person's
// phrases, then the table below, then the name of an action said as words. The words after
// a phrase that takes some ("open", "go to line") are taken from the transcript as it was,
// so that "Open main.c." opens main.c.
#include "voice/voice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum Arg { ARG_NONE, ARG_TEXT, ARG_NUMBER } Arg;

typedef struct Builtin {
    const char *phrase;
    VoiceCommandKind kind;
    const char *action;
    Arg arg;
    const char *then; // run after the words are typed
} Builtin;

#define A(phrase, action) {phrase, VOICE_CMD_ACTION, action, ARG_NONE, NULL}
#define PICK(phrase, action, arg) {phrase, VOICE_CMD_ACTION, action, arg, "picker-confirm"}

static const Builtin k_builtin[] = {
    // Words after the phrase.
    PICK("go to line", "go-to-line", ARG_NUMBER),
    PICK("line", "go-to-line", ARG_NUMBER),
    PICK("vai alla riga", "go-to-line", ARG_NUMBER),
    PICK("vai alla linea", "go-to-line", ARG_NUMBER),
    PICK("vai a riga", "go-to-line", ARG_NUMBER),
    PICK("riga", "go-to-line", ARG_NUMBER),
    PICK("open file", "find-file", ARG_TEXT),
    PICK("open", "find-file", ARG_TEXT),
    PICK("apri il file", "find-file", ARG_TEXT),
    PICK("apri file", "find-file", ARG_TEXT),
    PICK("apri", "find-file", ARG_TEXT),
    PICK("go to symbol", "go-to-symbol", ARG_TEXT),
    PICK("vai al simbolo", "go-to-symbol", ARG_TEXT),
    PICK("run command", "command-palette", ARG_TEXT),
    PICK("command", "command-palette", ARG_TEXT),
    PICK("esegui il comando", "command-palette", ARG_TEXT),
    PICK("esegui comando", "command-palette", ARG_TEXT),
    PICK("comando", "command-palette", ARG_TEXT),
    {"find in project", VOICE_CMD_ACTION, "find-in-project", ARG_TEXT, "project-search"},
    {"search project for", VOICE_CMD_ACTION, "find-in-project", ARG_TEXT, "project-search"},
    {"search in project", VOICE_CMD_ACTION, "find-in-project", ARG_TEXT, "project-search"},
    {"search the project for", VOICE_CMD_ACTION, "find-in-project", ARG_TEXT, "project-search"},
    {"cerca nel progetto", VOICE_CMD_ACTION, "find-in-project", ARG_TEXT, "project-search"},
    {"find", VOICE_CMD_ACTION, "find", ARG_TEXT, NULL},
    {"search for", VOICE_CMD_ACTION, "find", ARG_TEXT, NULL},
    {"search", VOICE_CMD_ACTION, "find", ARG_TEXT, NULL},
    {"cerca", VOICE_CMD_ACTION, "find", ARG_TEXT, NULL},
    {"type", VOICE_CMD_TYPE, NULL, ARG_TEXT, NULL},
    {"write", VOICE_CMD_TYPE, NULL, ARG_TEXT, NULL},
    {"scrivi", VOICE_CMD_TYPE, NULL, ARG_TEXT, NULL},
    {"digita", VOICE_CMD_TYPE, NULL, ARG_TEXT, NULL},
    {"ask the agent", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"ask agent", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"ask", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"agent", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"chiedi all agente", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"chiedi", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    {"agente", VOICE_CMD_AGENT, NULL, ARG_TEXT, NULL},
    // Just the phrase.
    A("save", "save"),
    A("salva", "save"),
    A("save all", "save-all"),
    A("salva tutto", "save-all"),
    A("undo", "undo"),
    A("annulla", "undo"),
    A("redo", "redo"),
    A("ripeti", "redo"),
    A("rifai", "redo"),
    A("copy", "copy"),
    A("copia", "copy"),
    A("cut", "cut"),
    A("taglia", "cut"),
    A("paste", "paste"),
    A("incolla", "paste"),
    A("select all", "select-all"),
    A("seleziona tutto", "select-all"),
    A("close tab", "close-tab"),
    A("close", "close-tab"),
    A("chiudi", "close-tab"),
    A("chiudi scheda", "close-tab"),
    A("chiudi la scheda", "close-tab"),
    A("new file", "new-file"),
    A("nuovo file", "new-file"),
    A("format", "format-document"),
    A("format document", "format-document"),
    A("formatta", "format-document"),
    A("formatta il documento", "format-document"),
    A("comment", "toggle-comment"),
    A("toggle comment", "toggle-comment"),
    A("commenta", "toggle-comment"),
    A("go to definition", "go-to-definition"),
    A("vai alla definizione", "go-to-definition"),
    A("find references", "find-references"),
    A("trova riferimenti", "find-references"),
    A("trova i riferimenti", "find-references"),
    A("rename", "rename"),
    A("rinomina", "rename"),
    A("next tab", "next-tab"),
    A("scheda successiva", "next-tab"),
    A("previous tab", "previous-tab"),
    A("scheda precedente", "previous-tab"),
    A("go back", "go-back"),
    A("back", "go-back"),
    A("indietro", "go-back"),
    A("torna indietro", "go-back"),
    A("terminal", "toggle-terminal"),
    A("terminale", "toggle-terminal"),
    A("new terminal", "new-terminal"),
    A("nuovo terminale", "new-terminal"),
    A("file tree", "toggle-file-tree"),
    A("albero dei file", "toggle-file-tree"),
    A("split right", "split-right"),
    A("dividi a destra", "split-right"),
    A("delete line", "delete-line"),
    A("cancella riga", "delete-line"),
    A("cancella la riga", "delete-line"),
    A("elimina riga", "delete-line"),
    A("duplicate line", "duplicate-line-down"),
    A("duplica riga", "duplicate-line-down"),
    A("duplica la riga", "duplicate-line-down"),
    A("next problem", "next-problem"),
    A("next error", "next-problem"),
    A("prossimo errore", "next-problem"),
    A("errore successivo", "next-problem"),
    A("command palette", "command-palette"),
    A("palette", "command-palette"),
    A("go to top", "move-document-start"),
    A("top of file", "move-document-start"),
    A("vai all inizio", "move-document-start"),
    A("inizio del file", "move-document-start"),
    A("go to bottom", "move-document-end"),
    A("end of file", "move-document-end"),
    A("vai alla fine", "move-document-end"),
    A("fine del file", "move-document-end"),
    A("agent panel", "agent-panel"),
    A("pannello agente", "agent-panel"),
    A("git panel", "git-panel"),
    A("pannello git", "git-panel"),
};

u32 voice_builtin_count(void) {
    return ARRAY_LEN(k_builtin);
}

const char *voice_builtin_action(u32 index) {
    if (index >= ARRAY_LEN(k_builtin)) return NULL;
    return k_builtin[index].action ? k_builtin[index].action : "";
}

// --- words ------------------------------------------------------------------------------

static bool is_word_byte(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
}

Str voice_normalize(Arena *arena, Str s, u32 **map) {
    char *out = arena_push(arena, s.len + 1, 1);
    u32 *m = map ? arena_push(arena, (s.len + 1) * sizeof(u32), _Alignof(u32)) : NULL;
    usize n = 0;
    bool space = false;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        if (!is_word_byte(c)) {
            space = n > 0;
            continue;
        }
        if (space) {
            if (m) m[n] = (u32)i;
            out[n++] = ' ';
            space = false;
        }
        if (m) m[n] = (u32)i;
        out[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    if (m) m[n] = (u32)s.len;
    out[n] = 0;
    if (map) *map = m;
    return (Str){out, n};
}

typedef struct NumberWord {
    const char *word;
    u32 value;
} NumberWord;

// English words are whole; Italian ones run together ("quarantadue"), so they are read as
// the longest piece that fits, then the next. "vent" and the like are the forms before
// "uno" and "otto" ("ventuno", "trentotto").
static const NumberWord k_numbers[] = {
    {"zero", 0},      {"one", 1},          {"two", 2},          {"three", 3},
    {"four", 4},      {"five", 5},         {"six", 6},          {"seven", 7},
    {"eight", 8},     {"nine", 9},         {"ten", 10},         {"eleven", 11},
    {"twelve", 12},   {"thirteen", 13},    {"fourteen", 14},    {"fifteen", 15},
    {"sixteen", 16},  {"seventeen", 17},   {"eighteen", 18},    {"nineteen", 19},
    {"twenty", 20},   {"thirty", 30},      {"forty", 40},       {"fifty", 50},
    {"sixty", 60},    {"seventy", 70},     {"eighty", 80},      {"ninety", 90},
    {"hundred", 100}, {"thousand", 1000},  {"uno", 1},          {"una", 1},
    {"un", 1},        {"due", 2},          {"tre", 3},          {"tré", 3},
    {"quattro", 4},   {"cinque", 5},       {"sei", 6},          {"sette", 7},
    {"otto", 8},      {"nove", 9},         {"dieci", 10},       {"undici", 11},
    {"dodici", 12},   {"tredici", 13},     {"quattordici", 14}, {"quindici", 15},
    {"sedici", 16},   {"diciassette", 17}, {"diciotto", 18},    {"diciannove", 19},
    {"venti", 20},    {"vent", 20},        {"trenta", 30},      {"trent", 30},
    {"quaranta", 40}, {"quarant", 40},     {"cinquanta", 50},   {"cinquant", 50},
    {"sessanta", 60}, {"sessant", 60},     {"settanta", 70},    {"settant", 70},
    {"ottanta", 80},  {"ottant", 80},      {"novanta", 90},     {"novant", 90},
    {"cento", 100},   {"cent", 100},       {"mille", 1000},     {"mila", 1000},
};

static bool add_number(u64 *total, u64 *current, u32 v) {
    if (v == 100)
        *current = (*current ? *current : 1) * 100;
    else if (v == 1000) {
        *total += (*current ? *current : 1) * 1000;
        *current = 0;
    } else
        *current += v;
    return *total + *current <= 10000000;
}

bool voice_parse_number(Str words, u32 *out) {
    words = str_trim(words);
    if (!words.len || words.len > 200) return false;
    bool digits = true;
    for (usize i = 0; i < words.len; i++) digits &= words.ptr[i] >= '0' && words.ptr[i] <= '9';
    if (digits) {
        if (words.len > 7) return false;
        u32 v = 0;
        for (usize i = 0; i < words.len; i++) v = v * 10 + (u32)(words.ptr[i] - '0');
        *out = v;
        return true;
    }
    u64 total = 0, current = 0;
    usize i = 0;
    bool any = false;
    while (i < words.len) {
        if (words.ptr[i] == ' ' || words.ptr[i] == '-') {
            i++;
            continue;
        }
        if (words.len - i >= 4 && !memcmp(words.ptr + i, "and ", 4)) { // "one hundred and two"
            i += 4;
            continue;
        }
        if (words.len - i >= 2 && !memcmp(words.ptr + i, "e ", 2)) { // "cento e due"
            i += 2;
            continue;
        }
        usize best = 0;
        u32 value = 0;
        for (usize k = 0; k < ARRAY_LEN(k_numbers); k++) {
            usize n = strlen(k_numbers[k].word);
            if (n > best && n <= words.len - i && !memcmp(words.ptr + i, k_numbers[k].word, n)) {
                best = n;
                value = k_numbers[k].value;
            }
        }
        if (!best) return false;
        if (!add_number(&total, &current, value)) return false;
        any = true;
        i += best;
    }
    if (!any) return false;
    *out = (u32)(total + current);
    return true;
}

// The words after a phrase, from the transcript as it was: trimmed, without the full stop
// the recogniser ends a sentence with, nor quotes around them.
static Str argument(Str original, usize from) {
    from = MIN(from, original.len);
    // `from` is the first letter of the words; a quote right before it goes too.
    Str s = str_trim(str_sub(original, from, original.len));
    static const char *const quotes[] = {"\"",           "'",        "\xe2\x80\x9c",
                                         "\xe2\x80\x9d", "\xc2\xab", "\xc2\xbb"};
    for (bool again = true; again && s.len;) {
        again = false;
        while (s.len && strchr(".!?,;:", s.ptr[s.len - 1])) {
            s.len--;
            again = true;
        }
        for (usize q = 0; q < ARRAY_LEN(quotes); q++) {
            Str mark = str_from_cstr(quotes[q]);
            if (str_ends_with(s, mark)) {
                s.len -= mark.len;
                again = true;
            }
            if (str_starts_with(s, mark)) {
                s = str_sub(s, mark.len, s.len);
                again = true;
            }
        }
        s = str_trim(s);
    }
    return s;
}

static void set_text(VoiceCommand *out, Str s) {
    usize n = MIN(s.len, sizeof out->text - 1);
    while (n && n < s.len && ((u8)s.ptr[n] & 0xC0) == 0x80) n--; // a whole character
    memcpy(out->text, s.ptr, n);
    out->text[n] = 0;
}

// Leaves out "please" and "per favore" at either end.
static Str without_courtesy(Str norm, usize *skipped) {
    *skipped = 0;
    static const char *const words[] = {"please", "per favore", "per piacere"};
    for (usize i = 0; i < ARRAY_LEN(words); i++) {
        Str w = str_from_cstr(words[i]);
        if (norm.len > w.len && str_starts_with(norm, w) && norm.ptr[w.len] == ' ') {
            *skipped += w.len + 1;
            norm = str_sub(norm, w.len + 1, norm.len);
        }
        if (norm.len > w.len && str_ends_with(norm, w) && norm.ptr[norm.len - w.len - 1] == ' ')
            norm.len -= w.len + 1;
    }
    return norm;
}

// Whether `norm` is `phrase`, or `phrase` and more words when `with_rest`; `rest` is where
// those start in `norm`.
static bool phrase_matches(Str norm, Str phrase, bool with_rest, usize *rest) {
    if (!with_rest) return str_eq(norm, phrase);
    if (norm.len <= phrase.len + 1 || !str_starts_with(norm, phrase) || norm.ptr[phrase.len] != ' ')
        return false;
    *rest = phrase.len + 1;
    return true;
}

void voice_command_parse(Str transcript, const VoiceSettings *settings,
                         bool (*exists)(const char *action), VoiceCommand *out) {
    *out = (VoiceCommand){0};
    ArenaMark scratch = scratch_begin(NULL);
    u32 *map;
    Str all = voice_normalize(scratch.arena, transcript, &map);
    usize skipped;
    Str norm = without_courtesy(all, &skipped);
    if (!norm.len) {
        scratch_end(scratch);
        return;
    }
    // The person's phrases first, then the longest built-in one that fits.
    for (u32 i = 0; settings && i < settings->phrase_count; i++) {
        const VoicePhrase *p = &settings->phrases[i];
        usize rest = 0;
        if (!phrase_matches(norm, str_from_cstr(p->phrase), p->has_text, &rest)) continue;
        out->kind = VOICE_CMD_ACTION;
        snprintf(out->action, sizeof out->action, "%s", p->action);
        if (p->has_text) set_text(out, argument(transcript, map[skipped + rest]));
        scratch_end(scratch);
        return;
    }
    const Builtin *best = NULL;
    usize best_rest = 0, best_len = 0;
    u32 number = 0;
    for (usize i = 0; i < ARRAY_LEN(k_builtin); i++) {
        const Builtin *b = &k_builtin[i];
        Str phrase = str_from_cstr(b->phrase);
        usize rest = 0;
        if (phrase.len <= best_len) continue;
        if (!phrase_matches(norm, phrase, b->arg != ARG_NONE, &rest)) continue;
        u32 n = 0;
        if (b->arg == ARG_NUMBER && !voice_parse_number(str_sub(norm, rest, norm.len), &n))
            continue;
        best = b;
        best_rest = rest;
        best_len = phrase.len;
        number = n;
    }
    if (best) {
        out->kind = best->kind;
        if (best->action) snprintf(out->action, sizeof out->action, "%s", best->action);
        if (best->then) snprintf(out->then, sizeof out->then, "%s", best->then);
        if (best->arg == ARG_NUMBER)
            snprintf(out->text, sizeof out->text, "%u", number);
        else if (best->arg == ARG_TEXT)
            set_text(out, argument(transcript, map[skipped + best_rest]));
        scratch_end(scratch);
        return;
    }
    // The name of an action, said: "toggle soft wrap".
    if (exists && norm.len < sizeof out->action) {
        char name[sizeof out->action];
        bool plain = true;
        for (usize i = 0; i < norm.len; i++) {
            char c = norm.ptr[i];
            plain &= (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ';
            name[i] = c == ' ' ? '-' : c;
        }
        name[norm.len] = 0;
        if (plain && exists(name)) {
            out->kind = VOICE_CMD_ACTION;
            snprintf(out->action, sizeof out->action, "%s", name);
            scratch_end(scratch);
            return;
        }
    }
    out->kind = VOICE_CMD_UNKNOWN;
    set_text(out, argument(transcript, 0));
    scratch_end(scratch);
}

// --- dictation --------------------------------------------------------------------------

static bool ascii_ieq(const char *a, const char *b, usize n) {
    for (usize i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return true;
}

// What recognisers write for what is not speech: "[BLANK_AUDIO]", "[Music]", "(music)". Never
// what is attached to a word, as an index or a call is: "a[i]", "f(x)".
static bool is_annotation(Str inner, bool square) {
    inner = str_trim(inner);
    if (!inner.len || inner.len > 40) return false;
    if (square && !(inner.ptr[0] >= 'A' && inner.ptr[0] <= 'Z')) return false;
    for (usize i = 0; i < inner.len; i++) {
        char c = inner.ptr[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ' ';
        if (!letter) return false;
    }
    if (square) return true;
    static const char *const known[] = {
        "music",  "musica", "silence", "silenzio",    "applause",  "applausi",  "laughter",
        "risate", "noise",  "rumore",  "blank audio", "inaudible", "inaudibile"};
    for (usize i = 0; i < ARRAY_LEN(known); i++)
        if (strlen(known[i]) == inner.len && ascii_ieq(inner.ptr, known[i], inner.len)) return true;
    return false;
}

typedef struct Spoken {
    const char *words;
    const char *text;
} Spoken;

static const Spoken k_spoken[] = {
    {"new paragraph", "\n\n"}, {"nuovo paragrafo", "\n\n"},
    {"new line", "\n"},        {"newline", "\n"},
    {"a capo", "\n"},          {"nuova riga", "\n"},
    {"nuova linea", "\n"},
};

static bool boundary_at(Str s, usize i) {
    return i >= s.len || !is_word_byte((u8)s.ptr[i]);
}

Str voice_dictation(Arena *arena, Str t, u32 before) {
    ByteBuf b = {0};
    t = str_trim(t);
    for (usize i = 0; i < t.len;) {
        char c = t.ptr[i];
        // Annotations go, with the space before them.
        if ((c == '[' || c == '(') && (i == 0 || t.ptr[i - 1] == ' ')) {
            usize close = str_find_char(str_sub(t, i + 1, t.len), c == '[' ? ']' : ')');
            if (close != STR_NPOS && is_annotation(str_sub(t, i + 1, i + 1 + close), c == '[')) {
                while (b.len && b.items[b.len - 1] == ' ') b.len--;
                i += close + 2;
                continue;
            }
        }
        // Spoken line breaks, at word boundaries, without the punctuation around them.
        bool spoken = false;
        if (i == 0 || boundary_at(t, i - 1)) {
            for (usize k = 0; k < ARRAY_LEN(k_spoken) && !spoken; k++) {
                usize n = strlen(k_spoken[k].words);
                if (n > t.len - i || !ascii_ieq(t.ptr + i, k_spoken[k].words, n) ||
                    !boundary_at(t, i + n))
                    continue;
                while (b.len && (b.items[b.len - 1] == ' ' || b.items[b.len - 1] == ',')) b.len--;
                array_append(&b, (const u8 *)k_spoken[k].text, strlen(k_spoken[k].text));
                i += n;
                while (i < t.len && strchr(" .,;:!?", t.ptr[i])) i++;
                spoken = true;
            }
        }
        if (spoken) continue;
        // One space between words; none at the start of a line.
        if (c == ' ' || c == '\t') {
            if (b.len && b.items[b.len - 1] != ' ' && b.items[b.len - 1] != '\n')
                array_push(&b, (u8)' ');
            i++;
            continue;
        }
        array_push(&b, (u8)c);
        i++;
    }
    while (b.len && b.items[b.len - 1] == ' ') b.len--;
    Str s = (Str){(const char *)b.items, b.len};
    bool joins = before && before < 128 && before != ' ' && before != '\t' && before != '\n' &&
                 !strchr("([{<\"'`/", (int)before) && s.len && !strchr(".,;:!?)]}>\n", s.ptr[0]);
    Str result = joins ? str_fmt(arena, " %.*s", STR_ARG(s)) : str_dup(arena, s);
    array_free(&b);
    return result;
}

// --- vocabulary -------------------------------------------------------------------------

#define VOCAB_WINDOW 4000
#define VOCAB_MAX_NAMES 30
#define VOCAB_MAX_BYTES 400

typedef struct Name {
    Str s;
    usize distance;
} Name;

static int by_distance(const void *a, const void *b) {
    const Name *x = a, *y = b;
    return x->distance < y->distance ? -1 : x->distance > y->distance;
}

// A name a recogniser would not spell by itself: with an underscore, or capitals inside.
static bool looks_like_code(Str w) {
    if (w.len < 4 || w.len > 40) return false;
    for (usize i = 0; i < w.len; i++)
        if (w.ptr[i] == '_' || (i && w.ptr[i] >= 'A' && w.ptr[i] <= 'Z')) return true;
    return false;
}

Str voice_vocabulary(Arena *arena, Str text, u32 cursor) {
    usize at = MIN((usize)cursor, text.len);
    usize from = at > VOCAB_WINDOW ? at - VOCAB_WINDOW : 0;
    usize to = MIN(at + VOCAB_WINDOW, text.len);
    Array(Name) names = {0};
    for (usize i = from; i < to;) {
        char c = text.ptr[i];
        bool start = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        if (!start) {
            i++;
            continue;
        }
        usize j = i;
        while (j < to && ((text.ptr[j] >= 'a' && text.ptr[j] <= 'z') ||
                          (text.ptr[j] >= 'A' && text.ptr[j] <= 'Z') ||
                          (text.ptr[j] >= '0' && text.ptr[j] <= '9') || text.ptr[j] == '_'))
            j++;
        Str w = str_sub(text, i, j);
        if (looks_like_code(w)) {
            usize d = j <= at ? at - j : i >= at ? i - at : 0;
            bool seen = false;
            for (usize k = 0; k < names.len && !seen; k++) {
                if (!str_eq(names.items[k].s, w)) continue;
                seen = true;
                names.items[k].distance = MIN(names.items[k].distance, d);
            }
            if (!seen) array_push(&names, ((Name){w, d}));
        }
        i = j;
    }
    if (!names.len) {
        array_free(&names);
        return (Str){0};
    }
    qsort(names.items, names.len, sizeof(Name), by_distance);
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"Names: ", 7);
    for (usize k = 0; k < names.len && k < VOCAB_MAX_NAMES; k++) {
        Str w = names.items[k].s;
        if (b.len + w.len + 3 > VOCAB_MAX_BYTES) break;
        if (k) array_append(&b, (const u8 *)", ", 2);
        array_append(&b, (const u8 *)w.ptr, w.len);
    }
    array_push(&b, (u8)'.');
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    array_free(&names);
    return out;
}
