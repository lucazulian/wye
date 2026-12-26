; A file of ISO 10303-21: a STEP model or an IFC building. An instance is "#12=NAME(...);":
; its number is a label where it is given and a variable where another instance names it.
(comment) @comment

(string) @string

(number) @number

(enumeration) @constant

[
  (null_value)
  (omitted_value)
] @constant.builtin

(instance_id) @label

(reference) @variable

(entity_name) @type

[
  (iso_start)
  (iso_end)
  "HEADER;"
  "DATA;"
  "ENDSEC;"
] @keyword
