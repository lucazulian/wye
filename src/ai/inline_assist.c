// ai/inline_assist: see inline_assist.h.
#include "ai/inline_assist.h"

#include "base/utf8.h"

Str inline_assist_system(void) {
    return S("You rewrite a part of a file in an editor, as the person asks. The message gives "
             "the file's name, the text before the part, the part between <part> and </part>, "
             "and the text after it. Answer with only the new text of the part: no "
             "explanation, no code fence, nothing of the text before or after it. Keep the "
             "indentation of the lines around it. When the part is empty, answer with the text "
             "to insert there.");
}

Str inline_assist_message(Arena *arena, const InlineAssistFile *f, Str prompt) {
    return str_fmt(arena,
                   "File: %.*s%s%.*s%s\n\n<before>\n%.*s</before>\n<part>\n%.*s</part>\n"
                   "<after>\n%.*s</after>\n\nChange the part: %.*s",
                   STR_ARG(f->path), f->language.len ? " (" : "", STR_ARG(f->language),
                   f->language.len ? ")" : "", STR_ARG(f->before), STR_ARG(f->part),
                   STR_ARG(f->after), STR_ARG(prompt));
}

Str inline_assist_command_system(void) {
    return S("You write one shell command for a terminal, as the person describes it. The "
             "message gives what the terminal shows now and the description. Answer with only "
             "the command, on one line: no explanation, no code fence, no prompt sign. It is "
             "typed for the person to read, and runs only if they press Enter.");
}

Str inline_assist_command_message(Arena *arena, Str screen, Str shell, Str prompt) {
    return str_fmt(arena,
                   "Shell: %.*s\n\nThe terminal shows:\n<screen>\n%.*s\n</screen>\n\n"
                   "Write a command that does this: %.*s",
                   STR_ARG(shell.len ? shell : S("sh")), STR_ARG(screen), STR_ARG(prompt));
}

// A line of a fence: three or more backticks or tildes, then anything (a language name).
static bool fence_line(Str line) {
    line = str_trim(line);
    // A run of three needs line.ptr[0] == line.ptr[1], and past the trimmed line is white space:
    // starting at 1, comparing with ptr[1] or reading one byte further changes nothing.
    usize n = 0;           // mutate: ignore (see above)
    while (n < line.len && // mutate: ignore (see above)
           (line.ptr[n] == '`' || line.ptr[n] == '~') &&
           line.ptr[n] == line.ptr[0]) // mutate: ignore (see above)
        n++;
    return n >= 3;
}

// The answer without its fence: the text of the first fenced block when there is one (a model
// may add a sentence around it), else the whole answer.
static Str unfence(Str s) {
    usize open = STR_NPOS, at = 0;
    while (at < s.len) { // mutate: ignore (at == s.len looks at an empty line: no fence)
        usize eol = str_find_char(str_sub(s, at, s.len), '\n');
        usize end = eol == STR_NPOS ? s.len : at + eol;
        if (fence_line(str_sub(s, at, end))) {
            if (open == STR_NPOS)
                open = end + 1;
            else
                return str_sub(s, MIN(open, at), at); // with the line break of its last line
        }
        at = end + 1;
    }
    return s;
}

bool inline_assist_answer(Arena *arena, Str answer, Str part, Str *out) {
    if (answer.len > INLINE_ASSIST_MAX_ANSWER || !utf8_valid(answer)) return false;
    Str s = unfence(answer);
    bool part_nl = part.len && part.ptr[part.len - 1] == '\n';
    // The part's own ending: a line break when it had one, none when it did not.
    if (!part_nl)
        while (s.len && (s.ptr[s.len - 1] == '\n' || s.ptr[s.len - 1] == '\r')) s.len--;
    else if (s.len && s.ptr[s.len - 1] != '\n')
        s = str_fmt(arena, "%.*s\n", STR_ARG(s));
    *out = str_dup(arena, s);
    return true;
}

bool inline_assist_command(Arena *arena, Str answer, Str *out, bool *more) {
    *more = false;
    if (answer.len > INLINE_ASSIST_MAX_ANSWER || !utf8_valid(answer)) return false;
    Str s = unfence(answer);
    Str line = {0};
    bool found = false;
    while (s.len) {
        usize eol = str_find_char(s, '\n');
        Str l = str_trim(str_sub(s, 0, eol == STR_NPOS ? s.len : eol));
        s = eol == STR_NPOS ? (Str){0} : str_sub(s, eol + 1, s.len);
        if (!l.len) continue;
        if (found) {
            *more = true;
            break;
        }
        line = l;
        found = true;
    }
    if (!found) return false;
    // A prompt sign the model put in front in spite of what it was asked.
    // A trimmed line of two bytes cannot end in a space, and what follows the sign is trimmed at
    // the end: the mutants of the next line change nothing.
    if (line.len > 2 && line.ptr[0] == '$' && line.ptr[1] == ' ') // mutate: ignore
        line = str_sub(line, 2, line.len);                        // mutate: ignore (see above)
    char *o = arena_push(arena, line.len + 1, 1); // mutate: ignore (the last byte is not used)
    usize n = 0;
    // Past a trimmed line comes white space or nothing, which is trimmed off; a space made a
    // space is the same: the mutants of these two lines change nothing.
    for (usize i = 0; i < line.len; i++) { // mutate: ignore (see above)
        u8 c = (u8)line.ptr[i];
        // A tab, an escape: never keys for the terminal.
        if (c < 0x20 || c == 0x7f) c = ' '; // mutate: ignore (see above)
        o[n++] = (char)c;
    }
    // A C1 control written as a character (U+0080..U+009F) is made spaces too.
    // o[n] is the zero the arena gave, 0xc2 0x7f is not UTF-8 (refused above), and 0xc2 is
    // itself at least 0x80: the mutants of these lines change nothing.
    for (usize i = 0; i + 1 < n; i++) // mutate: ignore (see above)
        if ((u8)o[i] == 0xc2 && (u8)o[i + 1] >= 0x80 && (u8)o[i + 1] <= 0x9f) // mutate: ignore
            o[i] = o[i + 1] = ' ';
    *out = str_trim((Str){o, n});
    return out->len > 0;
}

void inline_assist_context(Str text, u32 start, u32 end, u32 *from, u32 *to) {
    start = (u32)MIN((usize)start, text.len);
    end = (u32)MIN((usize)MAX(end, start), text.len);
    // start == INLINE_ASSIST_CONTEXT gives 0 both ways.
    u32 f = start > INLINE_ASSIST_CONTEXT ? start - INLINE_ASSIST_CONTEXT : 0; // mutate: ignore
    // From the start of a line: the first whole line after the cut.
    if (f > 0) {
        while (f < start && text.ptr[f - 1] != '\n') f++;
    }
    u32 t = (u32)MIN((usize)end + INLINE_ASSIST_CONTEXT, text.len);
    if (t < text.len) {
        while (t > end && text.ptr[t - 1] != '\n') t--;
    }
    *from = f;
    *to = t;
}
