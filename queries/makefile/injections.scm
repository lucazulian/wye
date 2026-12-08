; The commands of a recipe are shell. A line that starts with text is handed
; to bash up to its first variable reference, so `rm -f $(OUT)` colors rm and
; its flags while $(OUT), $@ and the rest keep make's colors. A line that
; starts with a reference, such as `$(CC) -o $@ $^`, stays make's alone: bash
; would take its first word for a command.
((recipe_line
  .
  (shell_text) @injection.content)
 (#set! injection.language "bash"))
