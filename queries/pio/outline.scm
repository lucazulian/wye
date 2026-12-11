(directive
  (directive_program
    program_name: _ @name)) @item

(define
  define_symbol: (symbol) @name) @item

(label
  label: (symbol) @name) @item

; The C or Python that goes with a program: "% c-sdk {".
(code_block
  (code_block_target) @name) @item
