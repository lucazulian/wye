#include "editor/emmet.h"

#include "base/array.h"

#include <stdio.h>
#include <string.h>

#define EMMET_MAX_OUT KB(64)
#define EMMET_MAX_NODES 1000u
#define EMMET_MAX_DEPTH 64u
#define EMMET_MAX_ABBREV 4096u

// --- Tables ---------------------------------------------------------------------------------

// An alias is written as an abbreviation of its own, read without aliases.
typedef struct EmmetAlias {
    const char *name;
    const char *abbrev;
} EmmetAlias;

#define EMMET_HTML5                                                                                \
    "{<!DOCTYPE html>}+html[lang=en]>(head>meta[charset=UTF-8]+meta[name=viewport "                \
    "content=\"width=device-width, initial-scale=1.0\"]+title{Document})+body"

static const EmmetAlias k_aliases[] = {
    {"!", EMMET_HTML5},
    {"html:5", EMMET_HTML5},
    {"a", "a[href]"},
    {"a:link", "a[href=http://]"},
    {"a:mail", "a[href=mailto:]"},
    {"a:blank", "a[href=http:// target=_blank rel=\"noopener noreferrer\"]"},
    {"abbr", "abbr[title]"},
    {"base", "base[href]"},
    {"link", "link[rel=stylesheet href]"},
    {"link:css", "link[rel=stylesheet href=style.css]"},
    {"link:favicon", "link[rel=\"shortcut icon\" type=image/x-icon href=favicon.ico]"},
    {"link:manifest", "link[rel=manifest href=manifest.json]"},
    {"meta:utf", "meta[http-equiv=Content-Type content=\"text/html;charset=UTF-8\"]"},
    {"meta:vp", "meta[name=viewport content=\"width=device-width, initial-scale=1.0\"]"},
    {"script:src", "script[src]"},
    {"script:module", "script[type=module src]"},
    {"img", "img[src alt]"},
    {"iframe", "iframe[src frameborder=0]"},
    {"ifr", "iframe[src frameborder=0]"},
    {"embed", "embed[src type]"},
    {"emb", "embed[src type]"},
    {"object", "object[data type]"},
    {"obj", "object[data type]"},
    {"area", "area[shape coords href alt]"},
    {"form", "form[action]"},
    {"form:get", "form[action method=get]"},
    {"form:post", "form[action method=post]"},
    {"label", "label[for]"},
    {"input", "input[type=text]"},
    {"inp", "input[type=text name id]"},
    {"input:hidden", "input[type=hidden name]"},
    {"input:h", "input[type=hidden name]"},
    {"input:text", "input[type=text name id]"},
    {"input:t", "input[type=text name id]"},
    {"input:search", "input[type=search name id]"},
    {"input:email", "input[type=email name id]"},
    {"input:url", "input[type=url name id]"},
    {"input:password", "input[type=password name id]"},
    {"input:p", "input[type=password name id]"},
    {"input:number", "input[type=number name id]"},
    {"input:tel", "input[type=tel name id]"},
    {"input:date", "input[type=date name id]"},
    {"input:range", "input[type=range name id]"},
    {"input:color", "input[type=color name id]"},
    {"input:checkbox", "input[type=checkbox name id]"},
    {"input:c", "input[type=checkbox name id]"},
    {"input:radio", "input[type=radio name id]"},
    {"input:r", "input[type=radio name id]"},
    {"input:file", "input[type=file name id]"},
    {"input:f", "input[type=file name id]"},
    {"input:submit", "input[type=submit value]"},
    {"input:s", "input[type=submit value]"},
    {"input:button", "input[type=button value]"},
    {"input:b", "input[type=button value]"},
    {"input:reset", "input[type=reset value]"},
    {"select", "select[name id]"},
    {"option", "option[value]"},
    {"opt", "option[value]"},
    {"textarea", "textarea[name id cols=30 rows=10]"},
    {"tarea", "textarea[name id cols=30 rows=10]"},
    {"btn", "button"},
    {"btn:s", "button[type=submit]"},
    {"btn:r", "button[type=reset]"},
    {"btn:b", "button[type=button]"},
    {"bq", "blockquote"},
    {"hdr", "header"},
    {"ftr", "footer"},
    {"sect", "section"},
    {"art", "article"},
    {"adr", "address"},
    {"str", "strong"},
    {"fig", "figure"},
    {"figc", "figcaption"},
    {"pic", "picture"},
    {"mn", "main"},
    {"cap", "caption"},
    {"colg", "colgroup"},
    {"fst", "fieldset"},
    {"leg", "legend"},
    {"optg", "optgroup"},
    {"prog", "progress"},
    {"out", "output"},
    {"dlg", "dialog"},
    {"src", "source"},
    {"ul+", "ul>li"},
    {"ol+", "ol>li"},
    {"dl+", "dl>dt+dd"},
    {"table+", "table>tr>td"},
    {"tr+", "tr>td"},
    {"select+", "select[name id]>option[value]"},
    {"optgroup+", "optgroup>option[value]"},
    {"colgroup+", "colgroup>col"},
    {"map+", "map[name]>area[shape coords href alt]"},
};

static const char *const k_void[] = {"area",  "base", "br",   "col",   "embed",  "hr",    "img",
                                     "input", "link", "meta", "param", "source", "track", "wbr"};

static const char *const k_inline[] = {
    "a",     "abbr",   "acronym", "b",      "bdi",      "bdo",  "big", "br",    "button", "cite",
    "code",  "data",   "del",     "dfn",    "em",       "i",    "img", "input", "ins",    "kbd",
    "label", "mark",   "meter",   "object", "output",   "q",    "s",   "samp",  "select", "small",
    "span",  "strong", "sub",     "sup",    "textarea", "time", "tt",  "u",     "var",    "wbr"};

// Attributes written without a value when none is given ("[disabled]").
static const char *const k_boolean[] = {
    "async",      "autofocus",      "autoplay", "checked",  "controls", "default",  "defer",
    "disabled",   "formnovalidate", "hidden",   "ismap",    "loop",     "multiple", "muted",
    "novalidate", "open",           "readonly", "required", "reversed", "selected"};

// The tag an element without a name gets inside a parent; elsewhere div, or span inside an
// inline element.
static const char *const k_implicit[][2] = {
    {"ul", "li"},         {"ol", "li"},           {"menu", "li"},         {"table", "tr"},
    {"tbody", "tr"},      {"thead", "tr"},        {"tfoot", "tr"},        {"tr", "td"},
    {"select", "option"}, {"optgroup", "option"}, {"datalist", "option"}, {"colgroup", "col"},
    {"map", "area"},      {"audio", "source"},    {"video", "source"},    {"picture", "source"}};

typedef struct CssProp {
    const char *abbr, *name, *fallback;
    bool unitless; // numbers without a unit stay so ("z10", "op0.5")
} CssProp;

static const CssProp k_css_props[] = {
    {"m", "margin", "", false},
    {"mt", "margin-top", "", false},
    {"mr", "margin-right", "", false},
    {"mb", "margin-bottom", "", false},
    {"ml", "margin-left", "", false},
    {"p", "padding", "", false},
    {"pt", "padding-top", "", false},
    {"pr", "padding-right", "", false},
    {"pb", "padding-bottom", "", false},
    {"pl", "padding-left", "", false},
    {"w", "width", "", false},
    {"h", "height", "", false},
    {"maw", "max-width", "", false},
    {"mah", "max-height", "", false},
    {"miw", "min-width", "", false},
    {"mih", "min-height", "", false},
    {"t", "top", "", false},
    {"r", "right", "", false},
    {"b", "bottom", "", false},
    {"l", "left", "", false},
    {"z", "z-index", "", true},
    {"pos", "position", "relative", false},
    {"d", "display", "block", false},
    {"v", "visibility", "hidden", false},
    {"ov", "overflow", "hidden", false},
    {"fl", "float", "left", false},
    {"cl", "clear", "both", false},
    {"c", "color", "#000", false},
    {"bg", "background", "", false},
    {"bgc", "background-color", "#fff", false},
    {"bgi", "background-image", "url()", false},
    {"fz", "font-size", "", false},
    {"fw", "font-weight", "bold", true},
    {"ff", "font-family", "", false},
    {"fs", "font-style", "italic", false},
    {"lh", "line-height", "", true},
    {"ta", "text-align", "left", false},
    {"td", "text-decoration", "none", false},
    {"tt", "text-transform", "uppercase", false},
    {"ti", "text-indent", "", false},
    {"ls", "letter-spacing", "", false},
    {"ws", "white-space", "nowrap", false},
    {"bd", "border", "", false},
    {"bdt", "border-top", "", false},
    {"bdr", "border-right", "", false},
    {"bdb", "border-bottom", "", false},
    {"bdl", "border-left", "", false},
    {"bdc", "border-color", "#000", false},
    {"bdw", "border-width", "", false},
    {"bds", "border-style", "solid", false},
    {"bdrs", "border-radius", "", false},
    {"op", "opacity", "", true},
    {"cur", "cursor", "pointer", false},
    {"zoom", "zoom", "", true},
    {"fx", "flex", "", true},
    {"fxd", "flex-direction", "column", false},
    {"fxw", "flex-wrap", "wrap", false},
    {"fxg", "flex-grow", "", true},
    {"fxs", "flex-shrink", "", true},
    {"fxb", "flex-basis", "", false},
    {"jc", "justify-content", "center", false},
    {"ai", "align-items", "center", false},
    {"ac", "align-content", "center", false},
    {"as", "align-self", "center", false},
    {"ord", "order", "", true},
    {"g", "gap", "", false},
    {"gap", "gap", "", false},
    {"gtc", "grid-template-columns", "", false},
    {"gtr", "grid-template-rows", "", false},
    {"bxsh", "box-shadow", "", false},
    {"bxz", "box-sizing", "border-box", false},
    {"trf", "transform", "", false},
    {"trs", "transition", "", false},
    {"ani", "animation", "", false},
    {"ol", "outline", "", false},
    {"va", "vertical-align", "middle", false},
    {"ct", "content", "''", false},
    {"lis", "list-style", "none", false},
    {"tov", "text-overflow", "ellipsis", false},
};

// Whole abbreviations that stand for a property and its value.
static const char *const k_css_snippets[][2] = {
    {"df", "display: flex"},
    {"dif", "display: inline-flex"},
    {"db", "display: block"},
    {"dib", "display: inline-block"},
    {"di", "display: inline"},
    {"dn", "display: none"},
    {"dg", "display: grid"},
    {"dig", "display: inline-grid"},
    {"dt", "display: table"},
    {"d:f", "display: flex"},
    {"d:b", "display: block"},
    {"d:ib", "display: inline-block"},
    {"d:n", "display: none"},
    {"d:g", "display: grid"},
    {"pos:a", "position: absolute"},
    {"poa", "position: absolute"},
    {"pos:r", "position: relative"},
    {"por", "position: relative"},
    {"pos:f", "position: fixed"},
    {"pof", "position: fixed"},
    {"pos:s", "position: static"},
    {"pos:st", "position: sticky"},
    {"jcc", "justify-content: center"},
    {"jcsb", "justify-content: space-between"},
    {"jcsa", "justify-content: space-around"},
    {"jcse", "justify-content: space-evenly"},
    {"jcfs", "justify-content: flex-start"},
    {"jcfe", "justify-content: flex-end"},
    {"aic", "align-items: center"},
    {"aifs", "align-items: flex-start"},
    {"aife", "align-items: flex-end"},
    {"ais", "align-items: stretch"},
    {"aib", "align-items: baseline"},
    {"fxdc", "flex-direction: column"},
    {"fxdr", "flex-direction: row"},
    {"fxdcr", "flex-direction: column-reverse"},
    {"fxdrr", "flex-direction: row-reverse"},
    {"fw:b", "font-weight: bold"},
    {"fwb", "font-weight: bold"},
    {"fw:n", "font-weight: normal"},
    {"fwn", "font-weight: normal"},
    {"fs:i", "font-style: italic"},
    {"fsi", "font-style: italic"},
    {"ta:c", "text-align: center"},
    {"tac", "text-align: center"},
    {"ta:l", "text-align: left"},
    {"tal", "text-align: left"},
    {"ta:r", "text-align: right"},
    {"tar", "text-align: right"},
    {"ta:j", "text-align: justify"},
    {"taj", "text-align: justify"},
    {"td:n", "text-decoration: none"},
    {"tdn", "text-decoration: none"},
    {"tdu", "text-decoration: underline"},
    {"ttu", "text-transform: uppercase"},
    {"ttl", "text-transform: lowercase"},
    {"ttc", "text-transform: capitalize"},
    {"ov:h", "overflow: hidden"},
    {"ovh", "overflow: hidden"},
    {"ova", "overflow: auto"},
    {"ovs", "overflow: scroll"},
    {"fl:l", "float: left"},
    {"fll", "float: left"},
    {"fl:r", "float: right"},
    {"flr", "float: right"},
    {"fl:n", "float: none"},
    {"cur:p", "cursor: pointer"},
    {"cup", "cursor: pointer"},
    {"bxzbb", "box-sizing: border-box"},
    {"bd:n", "border: none"},
    {"bdn", "border: none"},
    {"vh", "visibility: hidden"},
    {"vv", "visibility: visible"},
    {"wsnw", "white-space: nowrap"},
};

// Keywords written as letters in a value: "m:a", "bd1-s-#000".
static const char *const k_css_keywords[][2] = {
    {"a", "auto"},  {"n", "none"},   {"i", "inherit"}, {"h", "hidden"},
    {"s", "solid"}, {"d", "dashed"}, {"dt", "dotted"}, {"t", "transparent"},
};

// Letters after a number, and what they stand for.
static const char *const k_css_units[][2] = {
    {"p", "%"},       {"e", "em"},    {"r", "rem"}, {"x", "ex"},    {"%", "%"},   {"px", "px"},
    {"em", "em"},     {"rem", "rem"}, {"ex", "ex"}, {"vh", "vh"},   {"vw", "vw"}, {"vmin", "vmin"},
    {"vmax", "vmax"}, {"ch", "ch"},   {"fr", "fr"}, {"deg", "deg"}, {"s", "s"},   {"ms", "ms"},
    {"pt", "pt"},     {"cm", "cm"},   {"mm", "mm"}, {"in", "in"},
};

// --- Characters -----------------------------------------------------------------------------

static bool is_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static bool is_digit(int c) {
    return c >= '0' && c <= '9';
}
static bool is_alnum(int c) {
    return is_alpha(c) || is_digit(c);
}
static bool in_set(int c, const char *set) {
    return c > 0 && strchr(set, c) != NULL; // mutate: ignore (no set has a \x01)
}
static int lower(int c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; // mutate: ignore (no table has a 'z')
}

static bool eq_nocase(Str a, const char *b) {
    usize n = strlen(b);
    if (a.len != n) return false;
    for (usize i = 0; i < n; i++)
        if (lower((u8)a.ptr[i]) != (u8)b[i]) return false;
    return true;
}

static bool in_table(Str name, const char *const *table, usize count) {
    for (usize i = 0; i < count; i++)
        if (eq_nocase(name, table[i])) return true;
    return false;
}

// --- Abbreviation before the cursor ---------------------------------------------------------

static bool html_abbrev_char(int c) {
    return is_alnum(c) || in_set(c, "-_:.#$@!*+>^%/");
}
static bool html_abbrev_start(int c) {
    return is_alpha(c) || in_set(c, ".#[{(!");
}
static bool css_abbrev_char(int c) {
    return is_alnum(c) || in_set(c, "-:#.!%+");
}

// Whether the '>' at `at` ends a tag: a '<' before it on the same line, with no other '>'.
static bool closes_tag(Str s, usize at, usize limit) {
    for (usize j = at; j > limit; j--) {
        char c = s.ptr[j - 1];
        if (c == '<') return true;
        if (c == '>' || c == '\n') return false;
    }
    return false;
}

Str emmet_abbreviation_before(Str before, EmmetSyntax syntax) {
    usize end = before.len, i = end;
    usize limit =
        end > EMMET_MAX_ABBREV ? end - EMMET_MAX_ABBREV : 0; // mutate: ignore (0 either way)
    Str none = {before.ptr + end, 0};
    if (syntax == EMMET_CSS) {
        while (i > limit && css_abbrev_char((u8)before.ptr[i - 1])) i--;
        if (i == limit && limit > 0) return none;
        while (i < end && !is_alpha((u8)before.ptr[i])) i++;
        return str_sub(before, i, end);
    }
    u32 brackets = 0, braces = 0, parens = 0;
    while (i > limit) {
        u8 c = (u8)before.ptr[i - 1];
        if (braces) {
            if (c == '}') braces++;
            if (c == '{') braces--;
            i--;
            continue;
        }
        if (c == '}') {
            braces++;
            i--;
            continue;
        }
        if (brackets) {
            if (c == '"' || c == '\'') {
                usize j = i - 1;
                while (j > limit && (u8)before.ptr[j - 1] != c) j--;
                if (j == limit) return none;
                i = j - 1;
                continue;
            }
            if (c == '[') brackets--;
            if (c == ']') brackets++;
            i--;
            continue;
        }
        if (c == ']') {
            brackets++;
        } else if (c == ')') {
            parens++;
        } else if (c == '(') {
            if (!parens) break;
            parens--;
        } else if (!html_abbrev_char(c) || (c == '>' && closes_tag(before, i - 1, limit))) {
            break;
        }
        i--;
    }
    if (braces || brackets || (i == limit && limit > 0)) return none;
    if (i > 0 && before.ptr[i - 1] == '<') return none;
    while (i < end && !html_abbrev_start((u8)before.ptr[i])) i++;
    return str_sub(before, i, end);
}

// --- Parsing --------------------------------------------------------------------------------

typedef enum NodeKind { NODE_ELEMENT, NODE_TEXT, NODE_GROUP } NodeKind;

typedef struct Attr {
    Str name, value;
    bool has_value; // written "name=value"; otherwise a tab stop, or bare for a boolean
    bool expr;      // the value is a {expression}, braces included
    struct Attr *next;
} Attr;

typedef struct Node {
    NodeKind kind;
    Str name; // empty for an implicit tag
    Attr *attrs;
    Str text;
    bool has_text;
    u32 repeat;
    struct Node *parent, *first, *last, *next;
} Node;

typedef struct Parser {
    Arena *arena;
    Str s;
    usize pos;
    bool aliases;
    u32 depth;
} Parser;

static int peek_at(const Parser *p, usize ahead) {
    return p->pos + ahead < p->s.len ? (u8)p->s.ptr[p->pos + ahead] : -1;
}
static int peek(const Parser *p) {
    return peek_at(p, 0);
}

static Node *new_node(Arena *arena, NodeKind kind) {
    Node *n = arena_alloc(arena, Node);
    n->kind = kind;
    n->repeat = 1;
    return n;
}

static void append_node(Node *parent, Node *child) {
    child->parent = parent;
    if (parent->last)
        parent->last->next = child;
    else
        parent->first = child;
    parent->last = child;
}

static Attr *find_attr(Node *n, Str name) {
    for (Attr *a = n->attrs; a; a = a->next)
        if (str_eq(a->name, name)) return a;
    return NULL;
}

// A later attribute of the same name replaces the earlier one in its place.
static void set_attr(Arena *arena, Node *n, Attr attr) {
    Attr *a = find_attr(n, attr.name);
    if (a) {
        a->value = attr.value;
        a->has_value = attr.has_value;
        a->expr = attr.expr;
        return;
    }
    a = arena_alloc(arena, Attr);
    *a = attr;
    a->next = NULL; // mutate: ignore (attributes are made with no next)
    Attr **tail = &n->attrs;
    while (*tail) tail = &(*tail)->next;
    *tail = a;
}

static void add_class(Arena *arena, Node *n, Str name) {
    Attr *a = find_attr(n, S("class"));
    if (a && a->has_value && a->value.len && !a->expr) {
        a->value = str_fmt(arena, "%.*s %.*s", STR_ARG(a->value), STR_ARG(name));
        return;
    }
    set_attr(arena, n, (Attr){.name = S("class"), .value = name, .has_value = true});
}

static bool name_char(int c) {
    return is_alnum(c) || in_set(c, "-_:$@");
}
static bool ident_char(int c) {
    return c > ' ' && c != 0x7f && !in_set(c, ".#[]{}()>+^*\"'=");
}
static bool starts_item(int c) {
    return is_alpha(c) || in_set(c, "(.#[{!");
}

// From a '{' to just after its '}'. False when it is not closed.
static bool skip_braces(Parser *p) {
    u32 depth = 0;
    for (int c; (c = peek(p)) >= 0; p->pos++) {
        if (c == '\\' && peek_at(p, 1) >= 0) { // mutate: ignore (a '\\' last fails either way)
            p->pos++;
        } else if (c == '{') {
            depth++;
        } else if (c == '}' && --depth == 0) {
            p->pos++;
            return true;
        }
    }
    return false;
}

static bool parse_attrs(Parser *p, Node *n) {
    p->pos++; // '['
    for (;;) {
        while (peek(p) == ' ' || peek(p) == '\t') p->pos++;
        int c = peek(p);
        if (c < 0) return false; // mutate: ignore (a NUL is no attribute name either)
        if (c == ']') {
            p->pos++;
            return true;
        }
        usize start = p->pos;
        while ((c = peek(p)) > ' ' && !in_set(c, "=]\"'[{")) p->pos++;
        Attr attr = {.name = str_sub(p->s, start, p->pos)};
        if (!attr.name.len) return false;
        if (peek(p) == '=') {
            p->pos++;
            attr.has_value = true;
            int q = peek(p);
            if (q == '"' || q == '\'') {
                usize from = ++p->pos;
                while (peek(p) >= 0 && peek(p) != q) p->pos++;
                if (peek(p) < 0) return false; // mutate: ignore (the loop stops at no NUL)
                attr.value = str_sub(p->s, from, p->pos++);
            } else if (q == '{') {
                usize from = p->pos;
                if (!skip_braces(p)) return false;
                attr.value = str_sub(p->s, from, p->pos);
                attr.expr = true;
            } else {
                usize from = p->pos;
                while ((c = peek(p)) > ' ' && c != ']') p->pos++;
                attr.value = str_sub(p->s, from, p->pos);
            }
        }
        set_attr(p->arena, n, attr);
    }
}

static const char *find_alias(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_aliases); i++)
        if (str_eq(name, str_from_cstr(k_aliases[i].name))) return k_aliases[i].abbrev;
    return NULL;
}

static bool parse_seq(Parser *p, Node *root, bool in_group);

// The element takes the alias's name, attributes and children; an alias of several elements
// ("!") makes it a group.
static bool apply_alias(Parser *p, Node *n, const char *abbrev) {
    Parser sub = {.arena = p->arena, .s = str_from_cstr(abbrev)};
    Node *root = new_node(p->arena, NODE_GROUP);
    bool ok = parse_seq(&sub, root, false) && sub.pos == sub.s.len; // mutate: ignore (no ')')
    ASSERT(ok);                                                     // the table is ours
    Node *top = root->first;
    // Every alias is one element, or starts with a text ("!").
    if (!top->next && top->kind == NODE_ELEMENT && top->repeat == 1) { // mutate: ignore
        n->name = top->name;
        n->attrs = top->attrs;
        ASSERT(!top->has_text); // no such alias; a group of several would need its text
        root = top;
    } else {
        n->kind = NODE_GROUP;
        n->name = (Str){0};
    }
    n->first = root->first;
    n->last = root->last;
    for (Node *c = n->first; c; c = c->next) c->parent = n;
    return true;
}

static Node *parse_element(Parser *p) {
    Node *n = new_node(p->arena, NODE_ELEMENT);
    usize start = p->pos;
    if (peek(p) == '!') {
        p->pos++;
    } else if (is_alpha(peek(p))) {
        while (name_char(peek(p))) p->pos++;
    }
    n->name = str_sub(p->s, start, p->pos);
    if (n->name.len && p->aliases) {
        // "ul+" is an alias when the '+' does not lead to a sibling.
        const char *abbrev = NULL;
        if (peek(p) == '+' && !starts_item(peek_at(p, 1))) {
            abbrev = find_alias(str_sub(p->s, start, p->pos + 1));
            if (abbrev) p->pos++;
        }
        if (!abbrev) abbrev = find_alias(n->name);
        if (abbrev && !apply_alias(p, n, abbrev)) return NULL;
    }
    if (str_eq(n->name, S("!"))) return NULL; // "!" is only an alias
    bool any = n->name.len > 0 || n->kind == NODE_GROUP;
    for (;;) {
        int c = peek(p);
        if (!in_set(c, "#.[{")) break;
        if (n->kind == NODE_GROUP) return NULL;
        if (c == '#' || c == '.') {
            usize from = ++p->pos;
            while (ident_char(peek(p))) p->pos++;
            Str v = str_sub(p->s, from, p->pos);
            if (!v.len) return NULL;
            if (c == '#')
                set_attr(p->arena, n, (Attr){.name = S("id"), .value = v, .has_value = true});
            else
                add_class(p->arena, n, v);
        } else if (c == '[') {
            if (!parse_attrs(p, n)) return NULL;
        } else {
            usize from = p->pos;
            if (!skip_braces(p)) return NULL;
            Str text = str_sub(p->s, from + 1, p->pos - 1);
            n->text = n->has_text ? str_concat(p->arena, n->text, text) : text;
            n->has_text = true;
        }
        any = true;
    }
    if (!any) return NULL;
    if (n->kind == NODE_ELEMENT && !n->name.len && !n->attrs && n->has_text) n->kind = NODE_TEXT;
    return n;
}

static Node *parse_item(Parser *p) {
    Node *n;
    if (peek(p) == '(') {
        if (++p->depth > EMMET_MAX_DEPTH) return NULL;
        p->pos++;
        n = new_node(p->arena, NODE_GROUP);
        // A group cut short fails anyway: what follows is not read to the end.
        if (!parse_seq(p, n, true) || peek(p) != ')') return NULL; // mutate: ignore
        p->pos++;
        p->depth--;
    } else {
        n = parse_element(p);
        if (!n) return NULL;
    }
    if (peek(p) == '*') {
        p->pos++;
        u32 count = 0;
        usize from = p->pos;
        for (; is_digit(peek(p)); p->pos++) {
            count = count * 10 + (u32)(peek(p) - '0');
            if (count > EMMET_MAX_NODES) return NULL;
        }
        if (p->pos == from || count == 0) return NULL;
        n->repeat = count;
    }
    return n;
}

// Items joined by '>', '+' and '^', up to the end or, in a group, its ')'.
static bool parse_seq(Parser *p, Node *root, bool in_group) {
    Node *ctx = root;
    for (;;) {
        Node *n = parse_item(p);
        if (!n) return false;
        append_node(ctx, n);
        int c = peek(p);
        if (c == '^') {
            for (; peek(p) == '^'; p->pos++)
                if (ctx != root) ctx = ctx->parent;
            continue;
        }
        if (c == '>') {
            if (n->kind != NODE_ELEMENT) return false; // mutate: ignore (the '>' is left unread)
            ctx = n;
        } else if (c != '+') {
            // The callers check for the ')' and for the end too.
            return c < 0 || (in_group && c == ')'); // mutate: ignore
        }
        p->pos++;
    }
}

// --- Expansion ------------------------------------------------------------------------------

// "item$$" in the 3rd copy of 5 is "item03"; "$@-" counts down, "$@4" from 4; "\$" is a '$'.
static Str numbered(Arena *arena, Str raw, u32 index, u32 count) {
    if (str_find_char(raw, '$') == STR_NPOS) return raw;
    ByteBuf b = {0};
    for (usize i = 0; i < raw.len;) {
        char c = raw.ptr[i];
        if (c == '\\' && i + 1 < raw.len && raw.ptr[i + 1] == '$') {
            array_push(&b, (u8)'$');
            i += 2;
            continue;
        }
        if (c != '$') {
            array_push(&b, (u8)c);
            i++;
            continue;
        }
        usize width = 0;
        for (; i < raw.len && raw.ptr[i] == '$'; i++) width++;
        bool reverse = false;
        u64 start = 1;
        if (i + 1 < raw.len && raw.ptr[i] == '@' &&
            (raw.ptr[i + 1] == '-' || is_digit(raw.ptr[i + 1]))) {
            i++;
            if (raw.ptr[i] == '-') {
                reverse = true;
                i++;
            }
            if (i < raw.len && is_digit(raw.ptr[i])) {
                start = 0;
                for (; i < raw.len && is_digit(raw.ptr[i]); i++)
                    start = MIN(start * 10 + (u64)(raw.ptr[i] - '0'), 1000000000u);
            }
        }
        u64 n = reverse ? start + (count - index) : start + index - 1;
        char digits[24];
        int len = snprintf(digits, sizeof digits, "%llu", (unsigned long long)n);
        for (usize k = (usize)len; k < width; k++) array_push(&b, (u8)'0');
        array_append(&b, (const u8 *)digits, (usize)len);
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, which LeakSanitizer does not see on macOS)
    return out;
}

// An element or a text, with its copy number; the expanded tree that is written out.
typedef struct Inst {
    const Node *node; // NULL for the text of an element
    Str tag;          // the resolved tag, or the text
    bool text;
    u32 index, count; // for '$' in attributes
    struct Inst *first, *last, *next;
} Inst;

typedef struct Expander {
    Arena *arena;
    u32 nodes;
    bool ok;
} Expander;

static Inst *new_inst(Expander *e, Inst *parent, u32 index, u32 count) {
    if (++e->nodes > EMMET_MAX_NODES) {
        e->ok = false;
        return NULL;
    }
    Inst *in = arena_alloc(e->arena, Inst);
    in->index = index;
    in->count = count;
    if (parent->last)
        parent->last->next = in;
    else
        parent->first = in;
    parent->last = in;
    return in;
}

static Str implicit_tag(Str parent) {
    for (usize i = 0; i < ARRAY_LEN(k_implicit); i++)
        if (eq_nocase(parent, k_implicit[i][0])) return str_from_cstr(k_implicit[i][1]);
    if (in_table(parent, k_inline, ARRAY_LEN(k_inline))) return S("span");
    return S("div");
}

static void expand(Expander *e, const Node *first, Inst *parent, Str parent_tag, u32 index,
                   u32 count, u32 depth) {
    if (depth > EMMET_MAX_DEPTH) {
        e->ok = false;
        return;
    }
    for (const Node *n = first; n && e->ok; n = n->next) {
        for (u32 r = 1; r <= n->repeat && e->ok; r++) {
            u32 i = n->repeat > 1 ? r : index, c = n->repeat > 1 ? n->repeat : count;
            if (n->kind == NODE_GROUP) {
                // A group is no level of the output; the parser bounds how deep groups go.
                expand(e, n->first, parent, parent_tag, i, c, depth);
                continue;
            }
            Inst *in = new_inst(e, parent, i, c);
            if (!in) return;
            in->node = n;
            if (n->kind == NODE_TEXT) {
                in->text = true;
                in->tag = numbered(e->arena, n->text, i, c);
                continue;
            }
            in->tag = n->name.len ? numbered(e->arena, n->name, i, c) : implicit_tag(parent_tag);
            if (n->has_text) {
                Inst *t = new_inst(e, in, i, c);
                if (!t) return;
                t->text = true;
                t->tag = numbered(e->arena, n->text, i, c);
            }
            expand(e, n->first, in, in->tag, i, c, depth + 1);
        }
    }
}

// --- Writing --------------------------------------------------------------------------------

typedef struct Emitter {
    Arena *arena;
    EmmetSyntax syntax;
    ByteBuf out;
    u32 stop;
    bool ok;
} Emitter;

static void put(Emitter *m, Str s) {
    if (!m->ok) return;
    if (m->out.len + s.len > EMMET_MAX_OUT) {
        m->ok = false;
        return;
    }
    array_append(&m->out, (const u8 *)s.ptr, s.len);
}

static void put_literal(Emitter *m, Str s) {
    usize from = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c != '$' && c != '}' && c != '\\') continue;
        put(m, str_sub(s, from, i));
        put(m, S("\\"));
        from = i;
    }
    put(m, str_sub(s, from, s.len));
}

static void put_stop(Emitter *m) {
    char b[24];
    int n = snprintf(b, sizeof b, "${%u}", ++m->stop);
    put(m, (Str){b, (usize)n});
}

static void put_indent(Emitter *m, u32 level) {
    put(m, S("\n"));
    for (u32 i = 0; i < level; i++) put(m, S("\t"));
}

static bool list_inline(const Inst *first);

static bool inst_inline(const Inst *in) {
    if (in->text) return true;
    return in_table(in->tag, k_inline, ARRAY_LEN(k_inline)) && list_inline(in->first);
}

// Text and up to two inline elements stay on one line.
static bool list_inline(const Inst *first) {
    u32 elements = 0;
    for (const Inst *in = first; in; in = in->next) {
        if (!inst_inline(in)) return false;
        elements += !in->text;
    }
    return elements < 3;
}

static void put_attrs(Emitter *m, const Inst *in) {
    bool jsx = m->syntax == EMMET_JSX;
    for (const Attr *a = in->node->attrs; a; a = a->next) {
        Str name = numbered(m->arena, a->name, in->index, in->count);
        if (jsx && str_eq(name, S("class"))) name = S("className");
        if (jsx && str_eq(name, S("for"))) name = S("htmlFor");
        Str value = numbered(m->arena, a->value, in->index, in->count);
        if (!a->has_value && in_table(name, k_boolean, ARRAY_LEN(k_boolean))) {
            put(m, S(" "));
            put_literal(m, name);
            continue;
        }
        put(m, S(" "));
        put_literal(m, name);
        if (a->expr && jsx) {
            put(m, S("="));
            put_literal(m, value);
            continue;
        }
        Str quote = str_find_char(value, '"') == STR_NPOS ? S("\"") : S("'");
        put(m, S("="));
        put(m, quote);
        if (value.len)
            put_literal(m, value);
        else
            put_stop(m);
        put(m, quote);
    }
}

static void put_list(Emitter *m, const Inst *first, u32 level);

static void put_inst(Emitter *m, const Inst *in, u32 level) {
    if (in->text) {
        put_literal(m, in->tag);
        return;
    }
    put(m, S("<"));
    put_literal(m, in->tag);
    put_attrs(m, in);
    if (!in->first && in_table(in->tag, k_void, ARRAY_LEN(k_void))) {
        put(m, m->syntax == EMMET_JSX ? S(" />") : S(">"));
        return;
    }
    put(m, S(">"));
    if (in->first)
        put_list(m, in->first, level + 1);
    else
        put_stop(m);
    put(m, S("</"));
    put_literal(m, in->tag);
    put(m, S(">"));
}

static void put_list(Emitter *m, const Inst *first, u32 level) {
    bool inl = list_inline(first);
    for (const Inst *in = first; in && m->ok; in = in->next) {
        if (!inl) put_indent(m, level);
        put_inst(m, in, level);
    }
    if (!inl) put_indent(m, level - 1);
}

// --- CSS ------------------------------------------------------------------------------------

static const char *css_lookup(const char *const (*table)[2], usize count, Str key) {
    for (usize i = 0; i < count; i++)
        if (str_eq(key, str_from_cstr(table[i][0]))) return table[i][1];
    return NULL;
}

// One value of a property: "10" "-5" "1.5e" "100p" "#f0", or a keyword of k_css_keywords ("s").
// False when it is not one.
static bool css_value(Emitter *m, Str s, usize *pos, bool unitless) {
    usize i = *pos;
    if (i < s.len && s.ptr[i] == '#') {
        usize from = ++i;
        while (i < s.len && is_alnum(s.ptr[i])) i++;
        Str hex = str_sub(s, from, i);
        for (usize k = 0; k < hex.len; k++)
            if (!in_set(lower((u8)hex.ptr[k]), "0123456789abcdef"))
                return false; // mutate: ignore (the color is then left unread, which fails)
        if (!hex.len || hex.len > 8) return false; // mutate: ignore (left unread, which fails)
        // "#f" is "#fff", "#f0" is "#f0f0f0".
        put(m, S("#"));
        for (int k = 0; k < (hex.len <= 2 ? 3 : 1); k++) put(m, hex);
        *pos = i;
        return true;
    }
    if (i < s.len && is_alpha(s.ptr[i])) {
        usize from = i;
        while (i < s.len && is_alpha(s.ptr[i])) i++;
        Str word = str_sub(s, from, i);
        const char *kw = css_lookup(k_css_keywords, ARRAY_LEN(k_css_keywords), word);
        if (!kw) return false; // mutate: ignore (the word is then left unread, which fails)
        put(m, str_from_cstr(kw));
        *pos = i;
        return true;
    }
    usize from = i;
    if (i < s.len && s.ptr[i] == '-') i++;
    usize digits = i;
    while (i < s.len && is_digit(s.ptr[i])) i++;
    bool fraction = i < s.len && s.ptr[i] == '.';
    if (fraction) {
        usize dot = i++;
        while (i < s.len && is_digit(s.ptr[i])) i++;
        if (i == dot + 1) return false; // mutate: ignore ("1." is then left unread, which fails)
    }
    Str number = str_sub(s, from, i);
    if (i == digits) return false;
    usize unit_from = i;
    while (i < s.len && (is_alpha(s.ptr[i]) || s.ptr[i] == '%')) i++;
    Str unit = str_sub(s, unit_from, i);
    const char *u = NULL;
    if (unit.len) {
        u = css_lookup(k_css_units, ARRAY_LEN(k_css_units), unit);
        if (!u) return false; // mutate: ignore (the unit is then left unread, which fails)
    } else if (!unitless) {
        bool zero = true;
        for (usize k = 0; k < number.len; k++) zero &= in_set(number.ptr[k], "-0.");
        u = zero ? "" : fraction ? "em" : "px";
    }
    put(m, number);
    if (u) put(m, str_from_cstr(u));
    *pos = i;
    return true;
}

static bool css_one(Emitter *m, Str abbrev) {
    bool important = abbrev.len && abbrev.ptr[abbrev.len - 1] == '!';
    if (important) abbrev.len--;
    if (!abbrev.len) return false;
    const char *whole = css_lookup(k_css_snippets, ARRAY_LEN(k_css_snippets), abbrev);
    if (whole) {
        put(m, str_from_cstr(whole));
        put(m, important ? S(" !important;") : S(";"));
        return true;
    }
    usize mark = m->out.len;
    u32 stop = m->stop;
    // The longest property name whose rest reads as values.
    // 8 is more than the longest abbreviation of k_css_props.
    for (usize len = MIN(abbrev.len, (usize)8); len > 0; len--) { // mutate: ignore
        const CssProp *prop = NULL;
        for (usize i = 0; i < ARRAY_LEN(k_css_props) && !prop; i++)
            if (str_eq(str_sub(abbrev, 0, len), str_from_cstr(k_css_props[i].abbr)))
                prop = &k_css_props[i];
        if (!prop) continue;
        m->out.len = mark;
        m->stop = stop; // mutate: ignore (only an empty value, which never fails, takes a stop)
        put(m, str_from_cstr(prop->name));
        put(m, S(": "));
        Str rest = str_sub(abbrev, len, abbrev.len);
        bool ok = true;
        if (!rest.len) {
            char b[24];
            int n = snprintf(b, sizeof b, "${%u", ++m->stop);
            put(m, (Str){b, (usize)n});
            if (*prop->fallback) {
                put(m, S(":"));
                put_literal(m, str_from_cstr(prop->fallback));
            }
            put(m, S("}"));
        } else if (rest.ptr[0] == ':') {
            Str word = str_sub(rest, 1, rest.len);
            for (usize k = 0; k < word.len; k++) ok &= is_alnum(word.ptr[k]) || word.ptr[k] == '-';
            const char *kw = css_lookup(k_css_keywords, ARRAY_LEN(k_css_keywords), word);
            ok &= word.len > 0;
            put_literal(m, kw ? str_from_cstr(kw) : word);
        } else {
            usize pos = 0;
            ok = css_value(m, rest, &pos, prop->unitless);
            while (ok && pos < rest.len) {
                // '-' between values; a second one makes the next value negative.
                if (rest.ptr[pos] != '-') {
                    ok = false;
                    break;
                }
                pos++;
                put(m, S(" "));
                ok = css_value(m, rest, &pos, prop->unitless);
            }
        }
        if (!ok) continue;
        put(m, important ? S(" !important;") : S(";"));
        return true;
    }
    m->out.len = mark; // mutate: ignore (a failed expansion is thrown away)
    m->stop = stop;    // mutate: ignore (a failed expansion is thrown away)
    return false;
}

// --- Entry ----------------------------------------------------------------------------------

bool emmet_expand(Arena *arena, Str abbrev, EmmetSyntax syntax, Str *out) {
    if (!abbrev.len || abbrev.len > EMMET_MAX_ABBREV) return false;
    ArenaMark scratch = scratch_begin(arena);
    Emitter m = {.arena = scratch.arena, .syntax = syntax, .ok = true};
    bool ok;
    if (syntax == EMMET_CSS) {
        ok = true;
        usize from = 0;
        for (usize i = 0; i <= abbrev.len && ok; i++) {
            if (i < abbrev.len && abbrev.ptr[i] != '+') continue;
            if (from) put(&m, S("\n"));
            ok = css_one(&m, str_sub(abbrev, from, i));
            from = i + 1;
        }
    } else {
        Parser p = {.arena = scratch.arena, .s = abbrev, .aliases = true};
        Node *tree = new_node(scratch.arena, NODE_GROUP);
        ok = parse_seq(&p, tree, false) && p.pos == abbrev.len; // mutate: ignore (a ')' is unread)
        Inst root = {0}; // mutate: ignore (only its children are read)
        Expander e = {.arena = scratch.arena, .ok = true};
        if (ok) expand(&e, tree->first, &root, S(""), 1, 1, 0);
        ok = ok && e.ok;
        if (ok) {
            bool inl = list_inline(root.first);
            for (const Inst *in = root.first; in && m.ok; in = in->next) {
                if (!inl && in != root.first) put(&m, S("\n"));
                put_inst(&m, in, 0);
            }
        }
    }
    put(&m, S("$0"));
    ok = ok && m.ok;
    if (ok) *out = str_dup(arena, (Str){(const char *)m.out.items, m.out.len});
    array_free(&m.out);
    scratch_end(scratch); // mutate: ignore (the scratch arena is the thread's, freed later)
    return ok;
}
