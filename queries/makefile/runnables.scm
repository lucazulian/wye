; Targets that can be run: a ▶ in the gutter runs `make TARGET` in the dock.
; Special targets (.PHONY...), pattern rules and targets made of variables are
; not something to run by hand.
((rule
  (targets
    (word) @name) @item)
 (#not-match? @name "^\\.")
 (#not-match? @name "%")
 (#set! run.command "make -f {file} {name}"))
