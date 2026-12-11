; An ASCII STL file read with Bash's grammar: each line is a command, its first word the
; keyword, the rest numbers, but for the words that follow some keywords.
(command
  name: (command_name) @keyword)

(command
  argument: (_) @number)

(command
  name: (command_name) @_kind
  argument: (_) @keyword
  (#any-of? @_kind "facet" "outer")
  (#any-of? @keyword "normal" "loop"))

(command
  name: (command_name) @_kind
  argument: (_) @type
  (#any-of? @_kind "solid" "endsolid"))
