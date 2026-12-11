; Mnemonics as functions, directives as keywords, registers as constants.
(instruction
  kind: (word) @function)

(meta
  kind: (meta_ident) @keyword)

(reg) @variable.builtin

; A register without its "%" is a bare word, as a symbol is: only the usual names of x86,
; ARM, AArch64 and RISC-V registers keep the register color.
((reg
  (word) @variable)
  (#not-match? @variable "^([re]?[abcd]x|[abcd][lh]|[re]?(si|di|sp|bp|ip)|(si|di|sp|bp)l|r([89]|1[0-5])[dwb]?|[xyz]mm([0-9]|[12][0-9]|3[01])|[c-gs]s|k[0-7]|st[0-7]?|[xwbhsdqv]([0-9]|[12][0-9]|3[01])|w?sp|[xw]zr|lr|fp|pc|r([0-9]|1[0-5])|sb|sl|[acs]psr|zero|ra|gp|tp|t[0-6]|s([0-9]|1[01])|a[0-7]|f([0-9]|[12][0-9]|3[01])|f[ts]([0-9]|1[01])|fa[0-7]|[RE]?[ABCD]X|[ABCD][LH]|[RE]?(SI|DI|SP|BP|IP)|(SI|DI|SP|BP)L|R([89]|1[0-5])[DWB]?|[XYZ]MM([0-9]|[12][0-9]|3[01])|[C-GS]S|K[0-7]|ST[0-7]?|[XWBHSDQV]([0-9]|[12][0-9]|3[01])|W?SP|[XW]ZR|LR|FP|PC|R([0-9]|1[0-5])|SB|SL|[ACS]PSR|ZERO|RA|GP|TP|T[0-6]|S([0-9]|1[01])|A[0-7]|F([0-9]|[12][0-9]|3[01])|F[TS]([0-9]|1[01])|FA[0-7])$"))

(label
  [
    (ident)
    (meta_ident)
  ] @label)

(label
  name: (word) @label)

(const
  name: (word) @constant)

[
  (line_comment)
  (block_comment)
] @comment

(int) @number

(float) @number

(string) @string

[
  "byte"
  "word"
  "dword"
  "qword"
  "ptr"
  "rel"
  "label"
  "const"
] @keyword

[
  "+"
  "-"
  "*"
  "/"
  "%"
  "|"
  "^"
  "&"
  "!"
] @operator

[
  "("
  ")"
  "["
  "]"
  "{"
  "}"
  ","
  ":"
] @punctuation
