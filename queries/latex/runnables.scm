; A ▶ beside \documentclass builds the document that starts there with latexmk, in the dock.
((class_include
   path: (curly_group_path (path) @name)) @item
 (#set! run.command "latexmk -pdf -interaction=nonstopmode -halt-on-error {file}"))
