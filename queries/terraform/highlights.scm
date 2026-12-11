; Over the HCL colors: what Terraform gives a meaning to.

; The kinds of top-level block.
(config_file
  (body
    (block
      (identifier) @keyword
      (#any-of? @keyword "resource" "data" "variable" "output" "module" "provider" "locals"
        "terraform" "moved" "import" "removed" "check"))))

; The first label of a resource or data source is its type.
(config_file
  (body
    (block
      (identifier) @_kind
      .
      (string_lit
        (template_literal) @type)
      (#any-of? @_kind "resource" "data"))))

; The named values: var.region, local.name, module.vpc, each.key...
(variable_expr
  (identifier) @variable.builtin
  (#any-of? @variable.builtin "var" "local" "module" "data" "path" "terraform" "each" "count"
    "self"))

; Meta-arguments Terraform reads on every resource.
(attribute
  (identifier) @keyword
  (#any-of? @keyword "count" "for_each" "depends_on" "provider" "lifecycle"))

(block
  (identifier) @keyword
  (#any-of? @keyword "lifecycle" "dynamic" "provisioner" "connection" "content"))
