; The body of an environment, except the document's own: nobody indents a whole paper.
((generic_environment
   (begin name: (curly_group_text (text) @_name))) @indent
 (#not-eq? @_name "document"))

[
  (math_environment)
  (curly_group)
  (brack_group)
] @indent
