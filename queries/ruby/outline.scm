(module name: (_) @name) @item
(class name: (_) @name) @item
(method name: (_) @name) @item
(singleton_method name: (_) @name) @item

; RSpec
(call
  method: (identifier) @_method
  arguments: (argument_list . (string) @name)
  block: (_)
  (#any-of? @_method "describe" "context" "it" "specify")) @item
