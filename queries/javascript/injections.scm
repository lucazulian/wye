; Wye's own: the upstream query also carries a Glimmer pattern with captures
; and directives Wye does not use.

; Tagged template literals, in the language the tag names: json`[1, 2]`.
(call_expression
  function: [
    (identifier) @injection.language
    (member_expression
      property: (property_identifier) @injection.language)
  ]
  arguments: (template_string
    (string_fragment) @injection.content)
  (#set! injection.combined))

((regex_pattern) @injection.content
  (#set! injection.language "regex"))
