; AWK, Wye's own colors over tree-sitter-awk (MIT, see third_party/tree-sitter-awk/LICENSE).
; Later patterns win.

(identifier) @variable

; $0, $1, $NF: the fields of the record.
(field_ref) @variable.builtin
(field_ref "$" @operator)

((identifier) @variable.builtin
 (#any-of? @variable.builtin
  "ARGC" "ARGIND" "ARGV" "BINMODE" "CONVFMT" "ENVIRON" "ERRNO" "FIELDWIDTHS" "FILENAME" "FNR"
  "FPAT" "FS" "FUNCTAB" "IGNORECASE" "LINT" "NF" "NR" "OFMT" "OFS" "ORS" "PREC" "PROCINFO"
  "RLENGTH" "ROUNDMODE" "RS" "RSTART" "RT" "SUBSEP" "SYMTAB" "TEXTDOMAIN"))

(param_list (identifier) @variable.parameter)
(ns_qualified_name (namespace) @namespace)
(ns_qualified_name "::" @operator)

(func_def name: (identifier) @function)
(func_def name: (ns_qualified_name (identifier) @function))
(func_call name: (identifier) @function)
(func_call name: (ns_qualified_name (identifier) @function))

; The built-in functions, gawk's included.
[
  "and" "asort" "asorti" "bindtextdomain" "compl" "cos" "dcgettext" "dcngettext" "exp" "gensub"
  "gsub" "index" "int" "isarray" "length" "log" "lshift" "match" "mktime" "or" "patsplit" "rand"
  "rshift" "sin" "split" "sprintf" "sqrt" "srand" "strftime" "strtonum" "sub" "substr" "systime"
  "tolower" "toupper" "typeof" "xor"
] @function

[
  "BEGIN" "END" "BEGINFILE" "ENDFILE"
  "function" "func" "print" "printf" "getline"
  "if" "else" "do" "while" "for" "in" "switch" "case" "default"
  "delete" "return" "exit"
  (break_statement) (continue_statement) (next_statement) (nextfile_statement)
] @keyword

(directive ["@include" "@load" "@namespace"] @keyword)

(string) @string
(escape_sequence) @string.escape
(regex) @string.regex
(regex_constant "@" @operator)
(number) @number
(comment) @comment

(binary_exp
  ["^" "**" "*" "/" "%" "+" "-" "<" ">" "<=" ">=" "==" "!=" "~" "!~" "in" "&&" "||"] @operator)
(unary_exp ["!" "+" "-"] @operator)
(assignment_exp ["=" "+=" "-=" "*=" "/=" "%=" "^="] @operator)
(ternary_exp ["?" ":"] @operator)
(update_exp ["++" "--"] @operator)
(redirected_io_statement [">" ">>"] @operator)
(piped_io_statement ["|" "|&"] @operator)
(piped_io_exp ["|" "|&"] @operator)

[";" "," "(" ")" "[" "]" "{" "}"] @punctuation
