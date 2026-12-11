; Top-level definitions: functions, macros, methods, variables, classes, packages.
(source
  (list_lit
    (defun
      (defun_header
        function_name: (sym_lit) @name))) @item)

(source
  (list_lit
    .
    (sym_lit) @_def
    .
    [
      (sym_lit)
      (kwd_lit)
    ] @name
    (#match? @_def "^(defvar|defparameter|defconstant|defclass|defstruct|define-condition|deftype|defgeneric|defpackage)$")) @item)
