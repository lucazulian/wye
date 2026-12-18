; Perl, on tree-sitter-perl's grammar. The patterns follow upstream's highlight query, with the
; capture names Wye colors and without the predicates only Neovim has.
(comment) @comment
(pod) @comment
(data_section) @comment
(eof_marker) @keyword

[ "use" "no" "require" "package" "class" "role" ] @keyword
[ "if" "elsif" "unless" "else" ] @keyword
[ "while" "until" "for" "foreach" "continue" ] @keyword
[ "try" "catch" "finally" ] @keyword
[ "sub" "method" "async" "return" ] @keyword
[
  "defer" "do" "eval"
  "my" "our" "local" "state" "field"
  "last" "next" "redo" "goto"
  "undef" "await"
] @keyword
(yadayada) @keyword
(phaser_statement phase: _ @keyword)
(class_phaser_statement phase: _ @keyword)

[ "map" "grep" "sort" ] @function.builtin

(_ operator: _ @operator)
"\\" @operator
[
  "or" "xor" "and" "not"
  "eq" "ne" "cmp" "lt" "le" "ge" "gt"
  "isa"
] @keyword.operator
(conditional_expression [ "?" ":" ] @operator)

[ (number) (version) ] @number
(boolean) @boolean

[
  (string_literal)
  (interpolated_string_literal)
  (quoted_word_list)
  (command_string)
  (heredoc_content)
  (replacement)
  (transliteration_content)
] @string

[ (heredoc_token) (command_heredoc_token) (heredoc_end) ] @label

[ (escape_sequence) (escaped_delimiter) ] @string.escape

[ (quoted_regexp) (match_regexp) (regexp_content) ] @string.regex
(_ modifiers: _ @string.special)

(autoquoted_bareword) @string.special.key

(use_statement (package) @type)
(package_statement (package) @type)
(class_statement (package) @type)
(role_statement (package) @type)
(require_expression (bareword) @type)
(variable_declaration type: (package) @type)
(relational_expression operator: "isa" right: (bareword) @type)

(subroutine_declaration_statement name: (bareword) @function)
(method_declaration_statement name: (bareword) @function.method)
(prototype) @punctuation.bracket
(attribute_name) @attribute
(attribute_value) @string

(label) @label
(statement_label label: _ @label)

(function) @function
(function_call_expression (function) @function.call)
(method_call_expression (method) @function.method)
(method_call_expression invocant: (bareword) @type)
(func0op_call_expression function: _ @function.builtin)
(func1op_call_expression function: _ @function.builtin)

([ (function) (expression_statement (bareword)) ] @function.builtin
 (#match? @function.builtin
  "^(accept|atan2|bind|binmode|bless|crypt|chmod|chown|connect|die|dbmopen|exec|fcntl|flock|getpriority|getprotobynumber|gethostbyaddr|getnetbyaddr|getservbyname|getservbyport|getsockopt|glob|index|ioctl|join|kill|link|listen|mkdir|msgctl|msgget|msgrcv|msgsend|opendir|print|printf|push|pack|pipe|rename|rindex|read|recv|reverse|say|select|seek|semctl|semget|semop|send|setpgrp|setpriority|seekdir|setsockopt|shmctl|shmread|shmwrite|shutdown|socket|socketpair|split|sprintf|splice|substr|system|symlink|syscall|sysopen|sysseek|sysread|syswrite|tie|truncate|unlink|unpack|utime|unshift|vec|warn|waitpid|formline|open)$"))

[ (scalar) (array) (arraylen) (hash) ] @variable
(glob) @variable.builtin
(filehandle) @variable.builtin
(scalar_deref_expression [ "$" "*" ] @variable)
(array_deref_expression [ "@" "*" ] @variable)
(arraylen_deref_expression [ "$#" "*" ] @variable)
(hash_deref_expression [ "%" "*" ] @variable)
(amper_deref_expression [ "&" "*" ] @function.call)
(glob_deref_expression "*" @variable.builtin)
(glob_slot_expression "*" @variable.builtin)
(_
  [
    array: (_) @variable
    hash: (_) @variable
  ])

; $_, @ARGV, %ENV, $1, $@ and the rest of the variables Perl sets by itself.
([ (scalar) (array) (hash) (container_variable) (slice_container_variable)
   (keyval_container_variable) ] @variable.builtin
 (#match? @variable.builtin "^.((ENV|ARGV|INC|ARGVOUT|SIG|STDIN|STDOUT|STDERR)|[_ab]|[^A-Za-z_{]|[0-9]+|\\^.*)$"))

[ "=>" "," ";" "->" ] @punctuation.delimiter
[ "[" "]" "{" "}" "(" ")" ] @punctuation.bracket
