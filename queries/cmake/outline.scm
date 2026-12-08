; Functions and macros by name, and the targets the file makes.
(function_def
  (function_command
    (argument_list . (argument) @name))) @item

(macro_def
  (macro_command
    (argument_list . (argument) @name))) @item

((normal_command
  (identifier) @_command
  (argument_list . (argument) @name)) @item
 (#match? @_command "^(add_executable|add_library|add_custom_target|project)$"))
