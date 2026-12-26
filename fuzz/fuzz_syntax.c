// Random edits to buffers of the languages whose grammars have external scanners of their own,
// which are fed hostile text here, and of a few without: the incrementally maintained tree must
// equal a fresh parse, and highlighting must stay inside its buffer. And what the first and
// last lines of any bytes say of their language.
#include "language/language.h"

#include <stdlib.h>

static const char *k_bits[] = {"int x;\n",
                               "{",
                               "}",
                               "(",
                               ")",
                               "\"",
                               "/*",
                               "*/",
                               "\n",
                               " ",
                               "```c\n",
                               "```\n",
                               "# ",
                               "*a*",
                               "`c`",
                               "return 1;",
                               "\xE2\x82\xAC",
                               "- item\n",
                               "if (x) {\n}\n",
                               "[l](u)",
                               "#lang racket\n",
                               "(define (f x) x)\n",
                               "#|",
                               "|#",
                               "#<<END\n",
                               "<a b=\"c\">",
                               "</a>",
                               "<![CDATA[",
                               "]]>",
                               "<!DOCTYPE d [<!ENTITY e \"v\">]>",
                               "&e;",
                               "<!ELEMENT a (#PCDATA|b)*>\n",
                               "<!ATTLIST a id ID #REQUIRED>\n",
                               "<![INCLUDE[",
                               "(define-syntax-rule (m x) x)\n",
                               "(m 1)\n",
                               "_start:\n",
                               "mov %rax, 8(%rsp)\n",
                               "ldr x0, [sp, #16]!\n",
                               "{r0-r3}",
                               "dword ptr [ebx + 4]",
                               "const N 1 << 2\n",
                               ".asciz \"",
                               "/* ",
                               "(defun f (a &optional b) \"doc\" (loop for i from 1 collect i))\n",
                               "#|",
                               "#\\",
                               "(format t \"~a~%\")",
                               "(defvar v 1 \"doc\")\n",
                               "?\\(",
                               "`(a ,b ,@c)",
                               "#;",
                               "{:a 1}",
                               "#u8(1 2)",
                               "(define (f x) x)\n",
                               "<?php ",
                               "?>",
                               "<?=",
                               "<<<EOT\n",
                               "EOT;\n",
                               "<<<'N'\n",
                               "\"{$a->b}\"",
                               "#[Attr]",
                               "\"\"\"",
                               "$\"{x}\"",
                               "@\"",
                               "(* ",
                               "#= ",
                               "#[ ",
                               "{- ",
                               "\\(x)",
                               "    ",
                               "\n\t",
                               "end\n",
                               "# comment\n",
                               "diff --git a/x b/x\n",
                               "s\"${x}\"",
                               ":\n  ",
                               "<<EOT\n",
                               "<<-EOT\n",
                               "%{ if x }",
                               "%{ endif }",
                               "$fn = 32;",
                               "facet normal 0 0 1\n",
                               "vertex 1e-3 -2 3\n",
                               "% c-sdk {\n",
                               "%}\n",
                               ".program p\n",
                               "jmp x-- l [3]\n",
                               "''",
                               "''$",
                               "${",
                               "./a/b",
                               "<nixpkgs>",
                               "https://x.org/a",
                               "{ a ? 1, ... }: a",
                               "let x = 1; in x\n",
                               "\\${",
                               "<<\"END\";\n",
                               "END\n",
                               "=pod\n",
                               "=cut\n",
                               "qw(",
                               "s/a/b/e",
                               "__END__\n",
                               "$#{",
                               "sub f {",
                               "<<EOF\n",
                               "EOF\n",
                               "HEADER;\n",
                               "DATA;\n",
                               "ENDSEC;\n",
                               "#1=A('',(1.,$,*,.T.,#2));\n",
                               "#2=(A()B(#1));\n"};
static const char *k_languages[] = {
    "markdown",   "c",         "racket", "nix",    "xml",    "dtd",       "asm",
    "commonlisp", "elisp",     "lisp",   "php",    "fsharp", "julia",     "nim",
    "elm",        "gitcommit", "kotlin", "csharp", "swift",  "scala",     "graphql",
    "hcl",        "openscad",  "stl",    "pio",    "perl",   "caddyfile", "step"};
// Signature files, apart: the name is longer than the columns above.
static const char *k_more_languages[] = {"fsharp_signature"};
// Grammars with two valid trees for one text: an incremental parse, which reuses nodes, may keep
// the other one, without an error in either. F#: `s"${x}"` after other code is an application of
// `s` read as an identifier, or as a long identifier of one part.
static const char *k_ambiguous[] = {"fsharp"};

static bool is_ambiguous(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_ambiguous); i++)
        if (strcmp(name, k_ambiguous[i]) == 0) return true;
    return false;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    static LanguageRegistry *reg;
    if (!reg) reg = registry_new(true);
    // What a file's text says of its language, read from bytes that may be anything.
    Str raw = {(const char *)data, size};
    registry_for_content(reg, raw, str_sub(raw, size / 2, size));
    if (size < 2) return 0;
    usize pick = data[0] % (ARRAY_LEN(k_languages) + ARRAY_LEN(k_more_languages));
    const char *name = pick < ARRAY_LEN(k_languages)
                           ? k_languages[pick]
                           : k_more_languages[pick - ARRAY_LEN(k_languages)];
    const Language *lang = registry_find(reg, str_from_cstr(name));
    Buffer *buf = buf_new(1, S("int main(void) {\n    return 0;\n}\n"));
    Syntax *syn = syntax_new(buf, reg, lang, NULL);
    for (usize i = 1; i + 2 < size; i += 3) {
        u32 len = buf_len(buf);
        u32 start = (u32)data[i] * (len + 1) / 256;
        u32 end = MIN(len, start + (data[i + 1] & 1 ? data[i + 1] % 12 : 0));
        buf_edit(buf, start, end, str_from_cstr(k_bits[data[i + 2] % ARRAY_LEN(k_bits)]));
        if (data[i + 2] > 240) buf_undo(buf);
        if (data[i + 1] > 200) continue; // let edits pile up
        syntax_update(syn);
    }
    syntax_parse_now(syn);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(buf), scratch.arena);
    char *incremental = syntax_sexp(syn), *full = language_sexp(lang, text);
    ASSERT(incremental && full);
    // Error recovery may differ between an incremental and a fresh parse, and so may the tree
    // an ambiguous grammar keeps, so equality is required only when the text has no syntax
    // errors and the grammar has one tree for it.
    if (!strstr(full, "ERROR") && !strstr(full, "MISSING") && !is_ambiguous(name))
        ASSERT(strcmp(incremental, full) == 0);
    free(incremental);
    free(full);
    // Guard bytes around the style buffer catch any write outside the range.
    u8 *styles = arena_push(scratch.arena, text.len + 2, 1);
    styles[0] = styles[text.len + 1] = 0xAB;
    syntax_highlight(syn, 0, (u32)text.len, styles + 1);
    ASSERT(styles[0] == 0xAB && styles[text.len + 1] == 0xAB);
    for (usize i = 0; i < text.len; i++) ASSERT(styles[1 + i] < SYN_COUNT);
    u32 a, b;
    for (u32 row = 0; row < 8; row++) syntax_fold_at(syn, row, &a);
    syntax_indent_parent(syn, (u32)text.len / 2, &a);
    syntax_enclosing(syn, 0, 0, &a, &b);
    Outline outline = {0};
    syntax_outline(syn, scratch.arena, &outline);
    array_free(&outline);
    scratch_end(scratch);
    syntax_free(syn);
    buf_free(buf);
    return 0;
}
