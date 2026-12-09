; Wye's additions to the colors of tree-sitter-sql (MIT, see third_party/tree-sitter-sql/LICENSE),
; whose query comes first: on the same node, these patterns win.

; The quotes around a function's body, $$ or $name$. The body itself is parsed, and colored, as SQL.
(dollar_quote) @string

; NULL is a keyword in NOT NULL and the like, and a value, like TRUE and FALSE, where an expression
; is expected. Upstream colors it as a type everywhere.
(keyword_null) @keyword
(literal (keyword_null) @constant.builtin)
