; A block without labels goes by its type ("locals", "terraform"), one with labels by the
; last of them ("web" in resource "aws_instance" "web").
(block
  (identifier) @name
  .
  (block_start)) @item

(block
  (string_lit
    (template_literal) @name)
  .
  (block_start)) @item

; Settings at the top of the file, as in a .tfvars file.
(config_file
  (body
    (attribute
      (identifier) @name) @item))
