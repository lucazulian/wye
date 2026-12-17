#include "text/md_math.h"

#include "base/array.h"
#include "base/utf8.h"

#include <string.h>

typedef struct Symbol {
    const char *name, *text;
} Symbol;

// Commands that stand for one piece of text.
static const Symbol k_symbols[] = {
    {"alpha", "α"},       {"beta", "β"},       {"gamma", "γ"},      {"delta", "δ"},
    {"epsilon", "ε"},     {"varepsilon", "ε"}, {"zeta", "ζ"},       {"eta", "η"},
    {"theta", "θ"},       {"vartheta", "ϑ"},   {"iota", "ι"},       {"kappa", "κ"},
    {"lambda", "λ"},      {"mu", "μ"},         {"nu", "ν"},         {"xi", "ξ"},
    {"pi", "π"},          {"rho", "ρ"},        {"sigma", "σ"},      {"tau", "τ"},
    {"upsilon", "υ"},     {"phi", "φ"},        {"varphi", "φ"},     {"chi", "χ"},
    {"psi", "ψ"},         {"omega", "ω"},      {"Gamma", "Γ"},      {"Delta", "Δ"},
    {"Theta", "Θ"},       {"Lambda", "Λ"},     {"Xi", "Ξ"},         {"Pi", "Π"},
    {"Sigma", "Σ"},       {"Phi", "Φ"},        {"Psi", "Ψ"},        {"Omega", "Ω"},
    {"times", "×"},       {"cdot", "·"},       {"div", "÷"},        {"pm", "±"},
    {"mp", "∓"},          {"leq", "≤"},        {"le", "≤"},         {"geq", "≥"},
    {"ge", "≥"},          {"neq", "≠"},        {"ne", "≠"},         {"approx", "≈"},
    {"equiv", "≡"},       {"sim", "∼"},        {"propto", "∝"},     {"infty", "∞"},
    {"sum", "∑"},         {"prod", "∏"},       {"int", "∫"},        {"oint", "∮"},
    {"partial", "∂"},     {"nabla", "∇"},      {"forall", "∀"},     {"exists", "∃"},
    {"in", "∈"},          {"notin", "∉"},      {"subset", "⊂"},     {"subseteq", "⊆"},
    {"supset", "⊃"},      {"supseteq", "⊇"},   {"cup", "∪"},        {"cap", "∩"},
    {"emptyset", "∅"},    {"to", "→"},         {"rightarrow", "→"}, {"leftarrow", "←"},
    {"Rightarrow", "⇒"},  {"Leftarrow", "⇐"},  {"mapsto", "↦"},     {"leftrightarrow", "↔"},
    {"iff", "⇔"},         {"implies", "⇒"},    {"land", "∧"},       {"lor", "∨"},
    {"neg", "¬"},         {"ldots", "…"},      {"dots", "…"},       {"cdots", "⋯"},
    {"angle", "∠"},       {"degree", "°"},     {"circ", "∘"},       {"star", "⋆"},
    {"ell", "ℓ"},         {"hbar", "ℏ"},       {"langle", "⟨"},     {"rangle", "⟩"},
    {"lfloor", "⌊"},      {"rfloor", "⌋"},     {"lceil", "⌈"},      {"rceil", "⌉"},
    {"quad", "  "},       {"qquad", "    "},   {"left", ""},        {"right", ""},
    {"displaystyle", ""}, {"limits", ""},      {"nolimits", ""},    {"big", ""},
    {"Big", ""},          {"bigg", ""},        {"Bigg", ""},
};

// Characters that have a raised and a lowered form.
static const char *const k_super[][2] = {
    {"0", "⁰"}, {"1", "¹"}, {"2", "²"}, {"3", "³"}, {"4", "⁴"}, {"5", "⁵"}, {"6", "⁶"},
    {"7", "⁷"}, {"8", "⁸"}, {"9", "⁹"}, {"+", "⁺"}, {"-", "⁻"}, {"=", "⁼"}, {"(", "⁽"},
    {")", "⁾"}, {"n", "ⁿ"}, {"i", "ⁱ"}, {"x", "ˣ"}, {"y", "ʸ"}, {"a", "ᵃ"}, {"b", "ᵇ"},
    {"c", "ᶜ"}, {"d", "ᵈ"}, {"e", "ᵉ"}, {"k", "ᵏ"}, {"m", "ᵐ"}, {"t", "ᵗ"}, {"T", "ᵀ"},
};
static const char *const k_sub[][2] = {
    {"0", "₀"}, {"1", "₁"}, {"2", "₂"}, {"3", "₃"}, {"4", "₄"}, {"5", "₅"}, {"6", "₆"},
    {"7", "₇"}, {"8", "₈"}, {"9", "₉"}, {"+", "₊"}, {"-", "₋"}, {"=", "₌"}, {"(", "₍"},
    {")", "₎"}, {"a", "ₐ"}, {"e", "ₑ"}, {"i", "ᵢ"}, {"j", "ⱼ"}, {"k", "ₖ"}, {"m", "ₘ"},
    {"n", "ₙ"}, {"o", "ₒ"}, {"t", "ₜ"}, {"x", "ₓ"},
};

typedef struct Math {
    Str s;
    usize at;
    u32 depth;
} Math;

#define MATH_DEPTH_MAX 24

static void math_parse(Math *m, ByteBuf *out, char until);

static void put(ByteBuf *out, const char *text) {
    array_append(out, (const u8 *)text, strlen(text));
}

static bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// What follows a command or a ^ or _: a group in braces, a command, or one character.
static void argument(Math *m, ByteBuf *out) {
    while (m->at < m->s.len && m->s.ptr[m->at] == ' ') m->at++;
    if (m->at >= m->s.len) return;
    if (m->s.ptr[m->at] == '{') {
        m->at++;
        math_parse(m, out, '}');
        return;
    }
    // One command or one character (all the bytes of it), as a formula of its own.
    usize end = m->at + 1;
    if (m->s.ptr[m->at] == '\\') {
        while (end < m->s.len && is_letter(m->s.ptr[end])) end++;
        // mutate: ignore below: past the end nothing more is taken, and str_sub stops there.
        if (end == m->at + 1 && end < m->s.len) { // mutate: ignore
            // A backslash before a sign: the sign whole, as it may be several bytes.
            end++;
            while (end < m->s.len && !utf8_is_boundary((u8)m->s.ptr[end])) end++;
        }
    } else {
        while (end < m->s.len && !utf8_is_boundary((u8)m->s.ptr[end])) end++;
    }
    Math one = {str_sub(m->s, m->at, end), 0, m->depth};
    math_parse(&one, out, 0); // mutate: ignore: no formula holds the byte 0
    m->at = end;
}

// The raised or lowered form of some text, when every character of it has one.
static bool scripted(Str text, const char *const table[][2], usize rows, ByteBuf *out) {
    usize start = out->len;
    for (usize i = 0; i < text.len; i++) {
        const char *found = NULL;
        for (usize k = 0; k < rows && !found; k++)
            if (table[k][0][0] == text.ptr[i]) found = table[k][1];
        if (!found) {
            out->len = start;
            return false;
        }
        put(out, found);
    }
    return true;
}

static void script(Math *m, ByteBuf *out, bool up) {
    ByteBuf arg = {0};
    argument(m, &arg);
    Str text = {(const char *)arg.items, arg.len};
    bool done = up ? scripted(text, k_super, ARRAY_LEN(k_super), out)
                   : scripted(text, k_sub, ARRAY_LEN(k_sub), out);
    if (!done) {
        // No such characters: the plain sign, with brackets round more than one character.
        usize first = 1;
        while (first < text.len && !utf8_is_boundary((u8)text.ptr[first])) // mutate: ignore
            first++; // (past the end is the buffer's spare room, never written)
        bool one = text.len <= first;
        array_push(out, up ? '^' : '_');
        if (!one) array_push(out, '(');
        array_append(out, (const u8 *)text.ptr, text.len);
        if (!one) array_push(out, ')');
    }
    array_free(&arg); // mutate: ignore: a leak, which ASan reports
}

// An argument in brackets when it is more than one character, so that a/b stays unambiguous.
static void grouped(Math *m, ByteBuf *out) {
    ByteBuf arg = {0};
    argument(m, &arg);
    usize first = arg.len ? 1 : 0; // mutate: ignore: an empty argument is one either way
    while (first < arg.len && !utf8_is_boundary(arg.items[first])) first++;
    bool one = arg.len <= first;
    if (!one) array_push(out, '(');
    array_append(out, arg.items, arg.len);
    if (!one) array_push(out, ')');
    array_free(&arg); // mutate: ignore: a leak, which ASan reports
}

static void command(Math *m, ByteBuf *out) {
    usize start = m->at;
    while (m->at < m->s.len && is_letter(m->s.ptr[m->at])) m->at++;
    Str name = str_sub(m->s, start, m->at);
    if (!name.len) {
        // A backslash before something that is no letter: a space, a line break, or the sign.
        if (m->at >= m->s.len) return;
        char c = m->s.ptr[m->at++];
        bool blank = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (c == ',' || c == ';' || c == ':' || blank || c == '!' || c == '\\') {
            if (c != '!') array_push(out, ' ');
        } else {
            array_push(out, (u8)c);
        }
        return;
    }
    if (str_eq(name, S("frac")) || str_eq(name, S("dfrac")) || str_eq(name, S("tfrac"))) {
        grouped(m, out);
        array_push(out, '/');
        grouped(m, out);
        return;
    }
    if (str_eq(name, S("sqrt"))) {
        // An index in square brackets is left out.
        if (m->at < m->s.len && m->s.ptr[m->at] == '[') {
            usize close = str_find_char(str_sub(m->s, m->at, m->s.len), ']');
            if (close != STR_NPOS) m->at += close + 1;
        }
        put(out, "√");
        grouped(m, out);
        return;
    }
    if (str_eq(name, S("mathbb"))) {
        ByteBuf arg = {0};
        argument(m, &arg);
        static const Symbol k_bb[] = {{"N", "ℕ"}, {"Z", "ℤ"}, {"Q", "ℚ"},
                                      {"R", "ℝ"}, {"C", "ℂ"}, {"P", "ℙ"}};
        const char *found = NULL;
        for (usize k = 0; k < ARRAY_LEN(k_bb); k++)
            if (arg.len == 1 && arg.items[0] == (u8)k_bb[k].name[0]) found = k_bb[k].text;
        if (found)
            put(out, found);
        else
            array_append(out, arg.items, arg.len);
        array_free(&arg); // mutate: ignore: a leak, which ASan reports
        return;
    }
    // Commands that only say how their argument looks: the argument stays.
    static const char *const k_plain[] = {
        "text",         "mathrm", "mathbf", "mathit", "mathcal", "mathsf",   "textbf",
        "operatorname", "vec",    "hat",    "bar",    "tilde",   "overline", "boldsymbol"};
    for (usize k = 0; k < ARRAY_LEN(k_plain); k++)
        if (str_eq(name, str_from_cstr(k_plain[k]))) {
            argument(m, out);
            return;
        }
    for (usize k = 0; k < ARRAY_LEN(k_symbols); k++)
        if (str_eq(name, str_from_cstr(k_symbols[k].name))) {
            put(out, k_symbols[k].text);
            return;
        }
    // Not known: its name, as functions such as sin and log are written.
    array_append(out, (const u8 *)name.ptr, name.len);
}

static void math_parse(Math *m, ByteBuf *out, char until) {
    if (m->depth >= MATH_DEPTH_MAX) {
        // Too deep to follow: the rest of this group is left out.
        m->at = m->s.len;
        return;
    }
    m->depth++;
    while (m->at < m->s.len) {
        // A guard: out grows at most 3 bytes for 2 read, and less is read.
        if (out->len >= MD_MATH_MAX * 4) break; // mutate: ignore
        char c = m->s.ptr[m->at++];
        if (until && c == until) break;
        if (c == '\\') {
            command(m, out);
        } else if (c == '^' || c == '_') {
            script(m, out, c == '^');
        } else if (c == '{') {
            math_parse(m, out, '}');
        } else if (c == '}' || c == '&') {
            // A brace with no partner, or the column mark of a table: nothing to show.
        } else if (c == '\n' || c == '\t' || c == '\r') {
            if (out->len && array_last(out) != ' ') array_push(out, ' ');
        } else if (c == '~') {
            array_push(out, ' ');
        } else {
            array_push(out, (u8)c);
        }
    }
    m->depth--;
}

Str md_math_text(Arena *arena, Str latex) {
    // No more than MD_MATH_MAX bytes, cut where a character ends.
    usize len = MIN(latex.len, (usize)MD_MATH_MAX);
    // mutate: ignore below: len is 1 only when the formula is 1 byte, and then nothing is cut.
    while (len > 0 && len < latex.len && !utf8_is_boundary((u8)latex.ptr[len])) // mutate: ignore
        len--;
    Math m = {str_sub(latex, 0, len), 0, 0};
    ByteBuf out = {0};
    math_parse(&m, &out, 0); // mutate: ignore: no formula holds the byte 0
    usize a = 0, b = out.len;
    while (a < b && out.items[a] == ' ') a++;
    while (b > a && out.items[b - 1] == ' ') b--;
    // str_sub, as the buffer is null when nothing was written, and null + 0 is undefined.
    Str text = str_dup(arena, str_sub((Str){(const char *)out.items, out.len}, a, b));
    array_free(&out); // mutate: ignore: a leak, which ASan reports
    return text;
}
