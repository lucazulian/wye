// Spell checking: misspelled words of comments, strings and text files underlined with dots,
// suggestions for the word at the cursor, and words added to the person's or the project's
// dictionary. The words and the checking are workspace/spell.c; here are the dictionaries
// read in the background, what each view checks, and the actions.
//
// The dictionary is the project's, behind App.spell: a view reaches it through its project.
#include "app/app.h"

#include "platform/os.h"
#include "workspace/spell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DICTIONARY_BYTES MB(32)
#define MAX_CHECKED_BYTES MB(2) // a whole file is checked up to this size (next, the query)
#define MAX_SUGGESTIONS 8

static const char *const k_system_dictionaries[] = {
    "/usr/share/dict/words",
    "/usr/share/hunspell/en_US.dic",
    "/usr/share/myspell/en_US.dic",
    "/usr/share/hunspell/en_GB.dic",
    "/usr/local/share/hunspell/en_US.dic",
    "/opt/homebrew/share/hunspell/en_US.dic",
};

typedef struct Spell {
    SpellDict *dict;
    bool listed;  // a word list was read: without one nothing is marked
    bool enabled; // the setting, for the views
    bool names;
    u64 generation; // counts the loads, so an old one arriving late is dropped
    bool loading;
} Spell;


// --- dictionaries ------------------------------------------------------------------------------

typedef struct LoadJob {
    App *app;
    u64 generation;
    char **paths; // to read, in order; the last two are the person's and the project's own
    u32 count;
    SpellDict *dict;
    bool listed;
    bool english; // the English endings are tried
} LoadJob;

static void load_done(void *arg) {
    LoadJob *j = arg;
    Spell *sp = j->app->spell;
    if (sp && j->generation == sp->generation) {
        spell_free(sp->dict);
        sp->dict = j->dict;
        sp->listed = j->listed;
        sp->loading = false;
        j->app->dirty = true;
    } else {
        spell_free(j->dict);
    }
    for (u32 i = 0; i < j->count; i++) free(j->paths[i]);
    free(j->paths);
    free(j);
}

static void load_work(void *arg) {
    LoadJob *j = arg;
    j->dict = spell_new();
    spell_set_english_endings(j->dict, j->english);
    for (u32 i = 0; i < j->count; i++) {
        ArenaMark scratch = scratch_begin(NULL);
        FileInfo info = os_file_info(j->paths[i]);
        Str text;
        if (info.exists && !info.is_dir && info.size <= MAX_DICTIONARY_BYTES &&
            os_read_file(scratch.arena, j->paths[i], &text)) {
            // A Hunspell .dic comes with the affix rules of the .aff beside it, when there is
            // one: "gatto/O" is then also "gatti".
            Str aff = S("");
            usize len = strlen(j->paths[i]);
            if (len > 4 && !strcmp(j->paths[i] + len - 4, ".dic")) {
                char *aff_path = str_cstr(
                    scratch.arena, str_fmt(scratch.arena, "%.*s.aff", (int)(len - 4), j->paths[i]));
                FileInfo ai = os_file_info(aff_path);
                if (ai.exists && !ai.is_dir && ai.size <= MAX_DICTIONARY_BYTES &&
                    !os_read_file(scratch.arena, aff_path, &aff))
                    aff = S("");
            }
            u32 added = spell_add_hunspell(j->dict, text, aff);
            // The own dictionaries (the last two) do not make a word list.
            if (added && i + 2 < j->count) j->listed = true;
        }
        scratch_end(scratch);
    }
    pool_post_main(j->app->pool, load_done, j);
}

static char *own_dictionary(App *app, bool project) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path =
        project ? str_fmt(scratch.arena, "%s/.wye/dictionary.txt", app->root)
                : str_fmt(scratch.arena, "%.*s/dictionary.txt", STR_ARG(config_dir(scratch.arena)));
    char *out = strndup(path.ptr, path.len);
    ASSERT(out);
    scratch_end(scratch);
    return out;
}

// "~/x" from the home folder, "x" from the project's.
static char *resolve(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    const char *home = getenv("HOME");
    Str p = path[0] == '/' ? str_from_cstr(path)
            : path[0] == '~' && path[1] == '/' && home
                ? str_fmt(scratch.arena, "%s%s", home, path + 1)
                : str_fmt(scratch.arena, "%s/%s", app->root ? app->root : ".", path);
    char *out = strndup(p.ptr, p.len);
    ASSERT(out);
    scratch_end(scratch);
    return out;
}

void spell_configure(App *app) {
    const SpellSettings *s = &app->settings.spell;
    if (!app->spell) {
        app->spell = calloc(1, sizeof *app->spell);
        ASSERT(app->spell);
    }
    Spell *sp = app->spell;
    sp->enabled = s->enabled;
    sp->names = s->names;
    sp->generation++;
    if (!s->enabled) {
        spell_free(sp->dict);
        sp->dict = NULL;
        sp->listed = sp->loading = false;
        app->dirty = true;
        return;
    }
    LoadJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->generation = sp->generation;
    j->english = s->english_endings;
    u32 lists = s->dictionary_count ? s->dictionary_count : (u32)ARRAY_LEN(k_system_dictionaries);
    j->paths = calloc(lists + 2, sizeof *j->paths);
    ASSERT(j->paths);
    for (u32 i = 0; i < lists; i++)
        j->paths[j->count++] = s->dictionary_count ? resolve(app, s->dictionaries[i])
                                                   : strdup(k_system_dictionaries[i]);
    j->paths[j->count++] = own_dictionary(app, false);
    j->paths[j->count++] = app->no_project ? strdup("") : own_dictionary(app, true);
    sp->loading = true;
    pool_submit_named(app->pool, "Dictionary", load_work, j);
}

void spell_shutdown(App *app) {
    // A load still running finds no dictionary to hand its own to, and drops it.
    if (!app->spell) return;
    spell_free(app->spell->dict);
    free(app->spell);
    app->spell = NULL;
}

// --- what is checked -----------------------------------------------------------------------------

enum { CHECK_NONE, CHECK_PROSE, CHECK_NAMES };

// How the bytes of a style are checked: comments and strings as prose, and names when asked.
// Text without a grammar, and Markdown, are prose but for their code.
static u8 class_of(const Spell *sp, u8 style, bool prose_file) {
    if (prose_file)
        return style == SYN_none || style == SYN_emphasis || style == SYN_strong ||
                       style == SYN_title
                   ? CHECK_PROSE
                   : CHECK_NONE;
    if (style == SYN_comment || style == SYN_string) return CHECK_PROSE;
    if (sp->names && (style == SYN_function || style == SYN_type || style == SYN_variable ||
                      style == SYN_property || style == SYN_constant))
        return CHECK_NAMES;
    return CHECK_NONE;
}

static bool prose_file(const Syntax *syn) {
    const Language *lang = syn ? syntax_language(syn) : NULL;
    return !lang || str_eq(language_name(lang), S("markdown"));
}

// The misspelled words of text (whose first byte is at `base`), styled by `styles` (NULL: no
// grammar), apart from the one that ends at `typing`, which is still being written.
static u32 check(const Spell *sp, Str text, u32 base, const u8 *styles, bool prose, u32 typing,
                 SpellWord *out, u32 cap) {
    u32 n = 0;
    if (!sp->dict || !sp->listed || !sp->enabled) return 0;
    for (u32 i = 0; i < text.len && n < cap;) {
        u8 cls = styles ? class_of(sp, styles[i], prose) : prose ? CHECK_PROSE : CHECK_NONE;
        u32 j = i + 1;
        while (j < text.len && (styles ? class_of(sp, styles[j], prose) : cls) == cls) j++;
        if (cls != CHECK_NONE) {
            SpellWord w[256];
            u32 m = spell_words(str_sub(text, i, j), cls == CHECK_NAMES, w, ARRAY_LEN(w));
            for (u32 k = 0; k < m && n < cap; k++) {
                Str word = str_sub(text, i + w[k].start, i + w[k].end);
                u32 end = base + i + w[k].end;
                if (end == typing || spell_known(sp->dict, word)) continue;
                out[n++] = (SpellWord){base + i + w[k].start, end};
            }
        }
        i = j;
    }
    return n;
}

u32 spell_marks(const EditorView *view, const Rope *rope, u32 start, u32 end, const u8 *styles,
                u32 typing, Arena *arena, SpellWord **out) {
    const Spell *sp = view->app ? view->app->spell : NULL;
    *out = NULL;
    if (!sp->dict || !sp->listed || !sp->enabled || end <= start || (view->od && view->od->multi))
        return 0;
    // The text of a view without a document (the commit message) is prose too.
    bool prose = view->plain ? true : prose_file(view->syntax);
    if (!view->syntax && !view->plain && view->od && view->od->language) return 0; // not parsed yet
    Str text = {arena_push(arena, end - start + 1, 1), end - start};
    rope_read(rope, start, end, (char *)text.ptr);
    *out = arena_alloc_n(arena, SpellWord, 512);
    return check(sp, text, start, styles, prose, typing, *out, 512);
}

// The misspelled words of a whole document.
static u32 check_doc(OpenDoc *od, Arena *arena, SpellWord **out) {
    const Spell *sp = od->app->spell;
    const Rope *rope = buf_text(od->doc->buf);
    u32 len = MIN(rope_len(rope), MAX_CHECKED_BYTES);
    Str text = {arena_push(arena, len + 1, 1), len};
    rope_read(rope, 0, len, (char *)text.ptr);
    u8 *styles = NULL;
    if (od->syntax) {
        styles = arena_push_zero(arena, len + 1, 1);
        syntax_highlight(od->syntax, 0, len, styles);
    }
    *out = arena_alloc_n(arena, SpellWord, 4096);
    if (!od->syntax && od->language) return 0;
    return check(sp, text, 0, styles, prose_file(od->syntax), UINT32_MAX, *out, 4096);
}

static Tab *spell_tab(App *app) {
    Tab *t = app_text_tab(app);
    return t && t->kind == TAB_TEXT && !t->od->multi ? t : NULL;
}

bool spell_misspelled_at(App *app, Tab *t, u32 offset, u32 *start, u32 *end) {
    if (!t || t->kind != TAB_TEXT || t->od->multi) return false;
    UNUSED(app);
    ArenaMark scratch = scratch_begin(NULL);
    SpellWord *w;
    u32 n = check_doc(t->od, scratch.arena, &w);
    bool found = false;
    for (u32 i = 0; i < n && !found; i++)
        if (offset >= w[i].start && offset <= w[i].end) {
            *start = w[i].start;
            *end = w[i].end;
            found = true;
        }
    scratch_end(scratch);
    return found;
}

Str spell_misspelled_list(App *app, Arena *arena) {
    Tab *t = spell_tab(app);
    if (!t) return S("");
    SpellWord *w;
    u32 n = check_doc(t->od, arena, &w);
    const Rope *rope = buf_text(t->od->doc->buf);
    Str out = S("");
    for (u32 i = 0; i < n; i++) {
        char word[128];
        u32 len = MIN(w[i].end - w[i].start, (u32)sizeof word - 1);
        rope_read(rope, w[i].start, w[i].start + len, word);
        out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? "," : "", (int)len, word);
    }
    return out;
}

// --- actions -------------------------------------------------------------------------------


static bool asked_still_there(App *app) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i] == app->win->asked.spell.od)
            return buf_text_edit_count(app->win->asked.spell.od->doc->buf) ==
                   app->win->asked.spell.edits;
    return false;
}

static void add_word(App *app, const char *word, bool project) {
    Spell *sp = app->spell;
    if (project && app->no_project) {
        app_set_status(app, "open a folder first");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    char *path = own_dictionary(app, project);
    Str old = S("");
    os_read_file(scratch.arena, path, &old);
    if (project) {
        char *dir = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/.wye", app->root));
        os_make_dir(dir);
    }
    bool eol = !old.len || old.ptr[old.len - 1] == '\n';
    if (os_write_file(path,
                      str_fmt(scratch.arena, "%.*s%s%s\n", STR_ARG(old), eol ? "" : "\n", word))) {
        if (sp->dict) spell_add_word(sp->dict, str_from_cstr(word));
        app_set_status(app, "added \"%s\" to the %s dictionary", word,
                       project ? "project's" : "personal");
        app->dirty = true;
    } else {
        app_set_status(app, "cannot write %s", path);
    }
    free(path);
    scratch_end(scratch);
}

enum { CHOICE_ADD = 1000, CHOICE_ADD_PROJECT };

static void suggestion_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == CHOICE_ADD || item->ref == CHOICE_ADD_PROJECT) {
        add_word(app, app->win->asked.spell.word, item->ref == CHOICE_ADD_PROJECT);
        return;
    }
    if (!asked_still_there(app)) {
        app_set_status(app, "the text changed meanwhile");
        return;
    }
    Str with = str_from_cstr(item->label);
    Replacement r = {app->win->asked.spell.start, app->win->asked.spell.end, with};
    app_edit_doc(app, app->win->asked.spell.od, &r, 1);
    Tab *t = spell_tab(app);
    if (t && t->od == app->win->asked.spell.od)
        editor_set_cursor(t->ed, app->win->asked.spell.start + (u32)with.len);
}

// The misspelled word at the cursor, into app->win->asked.spell; false (and said) when there is
// none.
static bool ask_here(App *app, Tab **tab) {
    Spell *sp = app->spell;
    Tab *t = spell_tab(app);
    *tab = t;
    if (!sp->enabled) {
        app_set_status(app, "spell checking is off");
        return false;
    }
    if (!sp->listed) {
        app_set_status(app, sp->loading ? "the dictionary is still being read"
                                        : "spell checking: no dictionary found");
        return false;
    }
    u32 start, end;
    if (!t || !spell_misspelled_at(app, t, sel_head(editor_primary(t->ed)), &start, &end)) {
        app_set_status(app, "no misspelled word here");
        return false;
    }
    memset(&app->win->asked.spell, 0, sizeof app->win->asked.spell);
    app->win->asked.spell.od = t->od;
    app->win->asked.spell.start = start;
    app->win->asked.spell.end = end;
    app->win->asked.spell.edits = buf_text_edit_count(t->od->doc->buf);
    u32 len = MIN(end - start, (u32)sizeof app->win->asked.spell.word - 1);
    rope_read(buf_text(t->od->doc->buf), start, start + len, app->win->asked.spell.word);
    app->win->asked.spell.word[len] = 0;
    return true;
}

static void suggest(App *app) {
    Spell *sp = app->spell;
    Tab *t;
    if (!ask_here(app, &t)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str s[MAX_SUGGESTIONS];
    u32 n = spell_suggest(sp->dict, str_from_cstr(app->win->asked.spell.word), scratch.arena, s,
                          MAX_SUGGESTIONS);
    char title[200];
    snprintf(title, sizeof title, "Spelling of \"%s\"", app->win->asked.spell.word);
    picker_open_list(app, title, suggestion_answer);
    array_clear(&app->win->picker.all); // what an earlier list left
    for (u32 i = 0; i < n; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(s[i]));
        array_push(&app->win->picker.all, item);
    }
    PickItem add = {.ref = CHOICE_ADD}, project = {.ref = CHOICE_ADD_PROJECT};
    snprintf(add.label, sizeof add.label, "Add \"%s\" to Dictionary", app->win->asked.spell.word);
    snprintf(project.label, sizeof project.label, "Add \"%s\" to Project Dictionary",
             app->win->asked.spell.word);
    array_push(&app->win->picker.all, add);
    if (!app->no_project) array_push(&app->win->picker.all, project);
    app->win->picker.seen_edits = (usize)-1;
    scratch_end(scratch);
}

static void go_to(App *app, bool backward) {
    Spell *sp = app->spell;
    Tab *t = spell_tab(app);
    if (!t) return;
    ArenaMark scratch = scratch_begin(NULL);
    SpellWord *w;
    u32 n = check_doc(t->od, scratch.arena, &w);
    if (!n) {
        app_set_status(app, sp->listed || !sp->enabled ? "no misspelled words"
                                                       : "spell checking: no dictionary "
                                                         "found");
        scratch_end(scratch);
        return;
    }
    SelRange sel = editor_primary(t->ed);
    // Round the end of the file, as problems and changes do.
    u32 pick = backward ? n - 1 : 0;
    for (u32 i = 0; i < n; i++) {
        if (!backward && w[i].start > sel.start) {
            pick = i;
            break;
        }
        if (backward && w[i].end < sel.start) pick = i;
    }
    editor_select(t->ed, w[pick].start, w[pick].end);
    t->view.seen_revision = 0;
    app->dirty = true;
    scratch_end(scratch);
}

void act_spell(App *app, int what, int b) {
    UNUSED(b);
    Tab *t;
    switch (what) {
    case SPELL_SUGGEST:
        suggest(app);
        break;
    case SPELL_ADD:
    case SPELL_ADD_PROJECT:
        if (ask_here(app, &t)) add_word(app, app->win->asked.spell.word, what == SPELL_ADD_PROJECT);
        break;
    case SPELL_NEXT:
    case SPELL_PREVIOUS:
        go_to(app, what == SPELL_PREVIOUS);
        break;
    case SPELL_TOGGLE:
        app->settings.spell.enabled = !app->settings.spell.enabled;
        spell_configure(app);
        app_set_status(app, "spell checking %s", app->settings.spell.enabled ? "on" : "off");
        break;
    default:
        break;
    }
}

bool spell_enabled(App *app, const char *action) {
    Spell *sp = app->spell;
    if (!strcmp(action, "toggle-spell-check")) return true;
    Tab *t = spell_tab(app);
    if (!t || !sp->enabled || !sp->listed) return false;
    if (!strcmp(action, "spell-next") || !strcmp(action, "spell-previous")) return true;
    u32 s, e;
    return spell_misspelled_at(app, t, sel_head(editor_primary(t->ed)), &s, &e);
}
