; Each solid, by its name: the line after "solid".
((command
  name: (command_name) @_kind
  (#eq? @_kind "solid")) @item @name
  (#offset! @name 0 5 0 0))
